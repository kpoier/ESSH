#include "transfer.hpp"

#include "../../remote_directory.hpp"
#include "known_folders.hpp"
#include "process.hpp"

#include <array>
#include <filesystem>
#include <stdexcept>

namespace essh::platform::windows {
namespace {

namespace fs = std::filesystem;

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

std::optional<std::wstring> remote_path(const TransferTerminal& terminal, std::wstring path, bool upload)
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

    auto fallback = terminal.read_line(upload
        ? "\r\nESSH could not read the current directory. Remote absolute directory (Enter cancels): "
        : "\r\nESSH could not read the current directory. Remote absolute file (Enter cancels): ");
    if (!fallback || fallback->empty()) {
        return std::nullopt;
    }
    if (!fallback->starts_with(L'/')) {
        throw std::runtime_error("Remote absolute paths must start with /");
    }
    return fallback;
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
             std::string_view warning)
{
    terminal.write("\r\n  From: " + display_remote_directory(utf8(source))
        + "\r\n    To: " + display_remote_directory(utf8(destination)) + "\r\n");
    terminal.write(warning);
    terminal.discard_input();
    const auto answer = terminal.read_line("Proceed? [y/N] ");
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
    const auto input = terminal.read_line(
        "\r\nESSH upload. Ctrl+O to browse, or type/drop one file path and press Enter (empty cancels): ");
    if (!input || input->empty()) {
        return false;
    }
    // Windows Terminal supplies path text, sometimes with separator whitespace.
    const auto last = input->find_last_not_of(L" \t");
    if (last == input->npos) {
        return false;
    }
    const auto source = local_path(std::wstring_view(*input).substr(0, last + 1));
    if (!fs::is_regular_file(source)) {
        throw std::runtime_error("Local source is missing or is not a regular file");
    }
    auto target = terminal.read_line("Remote directory (Enter uses the current directory): ");
    if (!target) {
        return false;
    }
    const auto directory = remote_path(terminal, std::move(*target), true);
    if (!directory || stop.stop_requested()) {
        return false;
    }
    const auto folder = *directory + (directory->ends_with(L'/') ? L"" : L"/");
    if (!confirm(terminal, source.native(), shell.transfer_host + L':' + folder + source.filename().native(),
                 "A remote file with the same name may be overwritten.\r\n")) {
        return false;
    }
    terminal.write("ESSH uploading...\r\n");
    result = run_system_scp(shell.transfer_options, scp_local_path(source.native()),
                            scp_remote_path(shell.transfer_host, folder, false), stop);
    return true;
}

bool download_file(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop, ScpResult& result)
{
    auto input = terminal.read_line("\r\nESSH download. Remote file (Enter cancels): ");
    if (!input || input->empty()) {
        return false;
    }
    const auto remote = remote_path(terminal, std::move(*input), false);
    if (!remote) {
        return false;
    }
    const auto name = remote->substr(remote->rfind(L'/') + 1);
    if (name.empty() || name == L"." || name == L"..") {
        throw std::runtime_error("Enter the name of a single remote file");
    }
    const bool default_name = name.find_first_of(L"<>:\"\\|?*") == name.npos
        && !name.ends_with(L'.') && !name.ends_with(L' ');
    const auto local = terminal.read_line(default_name
        ? "\r\nLocal file or folder (Enter saves in Windows Downloads): "
        : "\r\nLocal file (choose a Windows file name, Enter cancels): ");
    if (!local || (local->empty() && !default_name)) {
        return false;
    }
    auto destination = local->empty() ? downloads_folder() : local_path(*local);
    if (fs::is_directory(destination)) {
        if (!default_name) {
            throw std::runtime_error("Remote filename requires a Windows filename in the destination");
        }
        destination /= name;
    }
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
                 replace ? "The existing local file will be overwritten.\r\n" : "")) {
        return false;
    }
    terminal.write("ESSH downloading... (Ctrl+C cancels)\r\n");
    StagedDownload staged(destination.parent_path());
    result = run_system_scp(shell.transfer_options, scp_remote_path(shell.transfer_host, *remote, true),
                            scp_local_path(staged.path()), stop, terminal.cancel_download);
    if (!stop.stop_requested()) {
        // SCP finishes its progress meter with LF, which may leave the cursor at the right edge.
        terminal.write(result.exit_code == 0 ? "\r" : "\r\n");
    }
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
        if (!attempted || result.exit_code == ERROR_CANCELLED) {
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
