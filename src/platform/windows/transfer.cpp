#include "transfer.hpp"

#include "../../remote_directory.hpp"
#include "process.hpp"

#include <array>
#include <filesystem>
#include <stdexcept>

namespace essh::platform::windows {
namespace {

namespace fs = std::filesystem;

class LocalInputMode {
public:
    explicit LocalInputMode(HANDLE console) : console_(console)
    {
        if (!GetConsoleMode(console_, &previous_)
            || !SetConsoleMode(console_, (previous_ & ~ENABLE_VIRTUAL_TERMINAL_INPUT)
                                          | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT)) {
            throw_windows_error("Setting console mode for local transfer input");
        }
    }

    ~LocalInputMode() { SetConsoleMode(console_, previous_); }
    LocalInputMode(const LocalInputMode&) = delete;
    LocalInputMode& operator=(const LocalInputMode&) = delete;

private:
    HANDLE console_;
    DWORD previous_;
};

std::wstring read_line(const TransferTerminal& terminal, std::string_view prompt, std::stop_token stop)
{
    if (stop.stop_requested()) {
        return {};
    }
    const LocalInputMode mode(terminal.input);
    terminal.write(prompt);
    std::wstring line;
    std::array<wchar_t, 256> buffer{};
    while (!stop.stop_requested()) {
        DWORD count = 0;
        if (!ReadConsoleW(terminal.input, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) {
            if (stop.stop_requested()) {
                return {};
            }
            throw_windows_error("Reading local transfer input");
        }
        const std::wstring_view chunk(buffer.data(), count);
        const auto end = chunk.find_first_of(L"\r\n");
        line.append(chunk.substr(0, end));
        if (line.size() > 32767) {
            throw std::runtime_error("Path is too long");
        }
        if (count == 0 || end != chunk.npos) {
            break;
        }
    }
    for (const wchar_t character : line) {
        if (character < L' ' || character == 0x7f) {
            throw std::runtime_error("Transfer input contains a control character");
        }
    }
    return line;
}

std::string utf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const auto size = static_cast<int>(text.size());
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, nullptr, 0,
                                           nullptr, nullptr);
    if (length == 0) {
        throw_windows_error("Encoding transfer path");
    }
    std::string result(length, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, result.data(), length,
                             nullptr, nullptr)) {
        throw_windows_error("Encoding transfer path");
    }
    return result;
}

std::wstring from_utf8(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const auto size = static_cast<int>(text.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (length == 0) {
        throw_windows_error("Decoding remote path");
    }
    std::wstring result(length, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, result.data(), length)) {
        throw_windows_error("Decoding remote path");
    }
    return result;
}

fs::path local_path(std::wstring_view input)
{
    if (input.size() >= 2 && input.starts_with(L'"') && input.ends_with(L'"')) {
        input = input.substr(1, input.size() - 2);
    }
    if (input.empty() || input.find_first_of(L"<>\"|?*") != input.npos
        || input.starts_with(LR"(\\.\)") || input.starts_with(LR"(\\?\)")
        || input.find(L':', fs::path(input).root_name().native().size()) != input.npos) {
        throw std::runtime_error("Enter a Windows file path");
    }
    return fs::absolute(input);
}

std::optional<std::wstring> remote_path(const TransferTerminal& terminal, std::wstring path, bool upload,
                                        std::stop_token stop)
{
    if (path.starts_with(L'/')) {
        return path;
    }
    if (auto directory = terminal.query_directory()) {
        auto absolute = from_utf8(*directory);
        if (!absolute.ends_with(L'/')) {
            absolute += L'/';
        }
        return absolute + path;
    }

    path = read_line(terminal, upload
        ? "\r\nESSH could not read the current directory. Remote absolute directory (Enter cancels): "
        : "\r\nESSH could not read the current directory. Remote absolute file (Enter cancels): ", stop);
    if (path.empty()) {
        return std::nullopt;
    }
    if (!path.starts_with(L'/')) {
        throw std::runtime_error("Remote absolute paths must start with /");
    }
    return path;
}

std::wstring scp_remote_path(std::wstring_view host, std::wstring_view path, bool download)
{
    constexpr std::wstring_view hex = L"0123456789ABCDEF";
    constexpr std::string_view uri_path_characters =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~/";
    std::wstring uri = L"scp://" + std::wstring(host) + L'/';
    for (const unsigned char byte : utf8(path)) {
        // Win32 scp rewrites backslashes before decoding the URI and applying the remote glob.
        if (download && std::string_view("\\*?[]{}").find(static_cast<char>(byte)) != std::string_view::npos) {
            uri += L"%5C";
        }
        if (uri_path_characters.find(static_cast<char>(byte)) != uri_path_characters.npos) {
            uri += byte;
        } else {
            uri += L'%';
            uri += hex[byte >> 4];
            uri += hex[byte & 0x0f];
        }
    }
    return uri;
}

std::wstring scp_local_path(std::wstring_view path)
{
    std::wstring literal;
    for (const wchar_t character : path) {
        // Win32 scp expands local arguments with GLOB_NOESCAPE before opening them.
        if (character == L'[' || character == L']') {
            literal.append({L'[', character, L']'});
        } else {
            literal += character;
        }
    }
    return literal;
}

class StagedDownload {
public:
    explicit StagedDownload(const fs::path& directory)
    {
        std::array<wchar_t, MAX_PATH> path{};
        if (!GetTempFileNameW(directory.c_str(), L"esh", 0, path.data())) {
            throw_windows_error("Creating a temporary download in the destination directory");
        }
        path_ = path.data();
    }

    ~StagedDownload() { if (!path_.empty()) { DeleteFileW(path_.c_str()); } }
    StagedDownload(const StagedDownload&) = delete;
    StagedDownload& operator=(const StagedDownload&) = delete;

    const std::wstring& path() const { return path_; }

    void publish(const fs::path& destination, bool replace)
    {
        if (!MoveFileExW(path_.c_str(), destination.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0)) {
            throw_windows_error("Saving the downloaded file");
        }
        path_.clear();
    }

private:
    std::wstring path_;
};

bool confirm(const TransferTerminal& terminal, std::wstring_view source, std::wstring_view destination,
             std::string_view warning, std::stop_token stop)
{
    terminal.write("\r\n  From: " + display_remote_directory(utf8(source))
        + "\r\n    To: " + display_remote_directory(utf8(destination)) + "\r\n");
    terminal.write(warning);
    FlushConsoleInputBuffer(terminal.input);
    const auto answer = read_line(terminal, "Proceed? [y/N] ", stop);
    return answer == L"y" || answer == L"Y";
}

void report_diagnostics(const TransferTerminal& terminal, std::string_view diagnostics)
{
    while (!diagnostics.empty()) {
        const auto newline = diagnostics.find('\n');
        auto line = diagnostics.substr(0, newline);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        terminal.write("  " + display_remote_directory(line) + "\r\n");
        if (newline == diagnostics.npos) {
            break;
        }
        diagnostics.remove_prefix(newline + 1);
    }
}

bool upload_file(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop, ScpResult& result)
{
    const auto input = read_line(terminal, "\r\nESSH upload. Local file (Enter cancels): ", stop);
    if (input.empty()) {
        return false;
    }
    const auto source = local_path(input);
    if (!fs::is_regular_file(source)) {
        throw std::runtime_error("Local source is missing or is not a regular file");
    }
    const auto directory = remote_path(terminal,
        read_line(terminal, "Remote directory (Enter uses the current directory): ", stop), true, stop);
    if (!directory || stop.stop_requested()) {
        return false;
    }
    const auto folder = *directory + (directory->ends_with(L'/') ? L"" : L"/");
    if (!confirm(terminal, source.native(), shell.transfer_host + L':' + folder + source.filename().native(),
                 "A remote file with the same name may be overwritten.\r\n", stop)) {
        return false;
    }
    terminal.write("ESSH uploading...\r\n");
    result = run_system_scp(shell.transfer_options, scp_local_path(source.native()),
                            scp_remote_path(shell.transfer_host, folder, false), stop);
    return true;
}

bool download_file(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop, ScpResult& result)
{
    auto input = read_line(terminal, "\r\nESSH download. Remote file (Enter cancels): ", stop);
    if (input.empty()) {
        return false;
    }
    const auto remote = remote_path(terminal, std::move(input), false, stop);
    if (!remote) {
        return false;
    }
    const auto name = remote->substr(remote->rfind(L'/') + 1);
    if (name.empty() || name == L"." || name == L"..") {
        throw std::runtime_error("Enter the name of a single remote file");
    }
    const bool default_name = name.find_first_of(L"<>:\"\\|?*") == name.npos
        && !name.ends_with(L'.') && !name.ends_with(L' ');
    const auto local = read_line(terminal, default_name
        ? "\r\nLocal file (Enter saves in the current Windows directory): "
        : "\r\nLocal file (choose a Windows file name, Enter cancels): ", stop);
    if (local.empty() && !default_name) {
        return false;
    }
    const auto destination = local_path(local.empty() ? name : local);
    const auto status = fs::symlink_status(destination);
    const bool replace = fs::exists(status);
    if (replace && !fs::is_regular_file(status)) {
        throw std::runtime_error("Local destination must be a regular file");
    }
    if (!fs::is_directory(destination.parent_path())) {
        throw std::runtime_error("Local destination directory does not exist");
    }
    const auto source = shell.transfer_host + L':' + *remote;
    if (!confirm(terminal, source, destination.native(),
                 replace ? "The existing local file will be overwritten.\r\n" : "", stop)) {
        return false;
    }
    terminal.write("ESSH downloading...\r\n");
    StagedDownload staged(destination.parent_path());
    result = run_system_scp(shell.transfer_options, scp_remote_path(shell.transfer_host, *remote, true),
                            scp_local_path(staged.path()), stop);
    if (result.exit_code == 0 && !stop.stop_requested()) {
        staged.publish(destination, replace);
    }
    return true;
}

} // namespace

void run_transfer(bool upload, const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop)
{
    if (shell.transfer_host.empty()) {
        terminal.write("\r\nESSH file transfer supports SSH aliases and [user@]host destinations.\r\n");
        return;
    }
    try {
        ScpResult result{};
        const bool attempted = upload ? upload_file(shell, terminal, stop, result)
                                      : download_file(shell, terminal, stop, result);
        if (stop.stop_requested()) {
            return;
        }
        if (!attempted) {
            terminal.write("ESSH transfer cancelled.\r\n");
        } else if (result.exit_code == 0) {
            terminal.write(upload ? "ESSH upload complete.\r\n" : "ESSH download complete.\r\n");
        } else {
            terminal.write("ESSH transfer failed (scp exit code " + std::to_string(result.exit_code) + ").\r\n");
            report_diagnostics(terminal, result.diagnostics);
        }
    } catch (const std::exception& error) {
        if (!stop.stop_requested()) {
            terminal.write("ESSH transfer failed: " + display_remote_directory(error.what()) + "\r\n");
        }
    }
}

} // namespace essh::platform::windows
