#include "transfer.hpp"

#include "../../remote_directory.hpp"
#include "known_folders.hpp"
#include "process.hpp"
#include "sftp_directory.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <set>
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

std::wstring in_remote_directory(std::string_view directory, std::wstring_view path)
{
    auto absolute = from_utf8(directory);
    if (!absolute.ends_with(L'/')) {
        absolute += L'/';
    }
    absolute += path;
    return absolute;
}

std::optional<std::wstring> remote_path(const TransferTerminal& terminal, std::wstring path, bool upload,
                                        const std::optional<std::string>& current_directory = std::nullopt,
                                        const CompletePath& complete = {})
{
    if (path.starts_with(L'/')) {
        return path;
    }
    if (const auto directory = current_directory ? current_directory : terminal.query_directory(false)) {
        return in_remote_directory(*directory, path);
    }

    auto fallback = terminal.read_line(upload
        ? "\r\nESSH could not read the current directory. Remote absolute directory (Enter cancels): "
        : "\r\nESSH could not read the current directory. Remote absolute file (Enter cancels): ", complete);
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
    if (!stop.stop_requested()) {
        // The live SCP meter ends with LF. Restore the left margin for ESSH status.
        terminal.write(result.exit_code == 0 ? "\r" : "\r\n");
    }
    return true;
}

ScpResult download_one(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop,
                       std::wstring_view remote, const fs::path& destination, bool replace)
{
    terminal.write("ESSH downloading... (Ctrl+C cancels)\r\n");
    StagedDownload staged(destination.parent_path());
    auto result = run_system_scp(shell.transfer_options, scp_remote_path(shell.transfer_host, remote, true),
                                 scp_local_path(staged.path()), stop, terminal.cancel_download);
    if (!stop.stop_requested()) {
        // SCP finishes its progress meter with LF, which may leave the cursor at the right edge.
        terminal.write(result.exit_code == 0 ? "\r" : "\r\n");
        if (result.exit_code == 0) {
            staged.publish(destination, replace);
        }
    }
    return result;
}

bool star_matches(std::string_view pattern, std::string_view name)
{
    std::size_t token = 0;
    std::size_t position = 0;
    std::size_t star = pattern.npos;
    std::size_t retry = 0;
    while (position < name.size()) {
        if (token < pattern.size() && pattern[token] == '*') {
            star = token++;
            retry = position;
        } else if (token < pattern.size() && pattern[token] == name[position]) {
            ++token;
            ++position;
        } else if (star != pattern.npos) {
            token = star + 1;
            position = ++retry;
        } else {
            return false;
        }
    }
    return pattern.substr(token).find_first_not_of('*') == pattern.npos;
}

bool windows_file_name(std::wstring_view name)
{
    if (name.empty() || name.find_first_of(L"<>:\"/\\|?*") != name.npos
        || name.ends_with(L'.') || name.ends_with(L' ')
        || std::ranges::any_of(name, [](wchar_t character) { return character < L' '; })) {
        return false;
    }
    auto stem = std::wstring(name.substr(0, name.find(L'.')));
    stem.erase(stem.find_last_not_of(L' ') + 1);
    for (auto& character : stem) {
        if (character >= L'a' && character <= L'z') {
            character -= L'a' - L'A';
        }
    }
    constexpr std::wstring_view devices[]{L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    constexpr std::wstring_view port_numbers = L"123456789\u00B9\u00B2\u00B3";
    return std::ranges::find(devices, stem) == std::end(devices)
        && !(stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT"))
             && port_numbers.find(stem.back()) != port_numbers.npos);
}

struct BatchItem {
    std::wstring remote;
    fs::path relative;
    bool directory;
    bool replace = false;
};

struct BatchDownload {
    struct Skipped {
        std::wstring path;
        std::string_view reason;
    };
    std::vector<BatchItem> items;
    std::vector<Skipped> skipped;
};

constexpr std::size_t batch_limit = 20000;

void list_batch(SftpDirectory& sftp, std::wstring_view remote, const fs::path& relative,
                std::optional<std::string_view> pattern, BatchDownload& plan, unsigned depth = 0)
{
    if (depth > 128) {
        throw std::runtime_error("The remote directory is too deeply nested");
    }
    for (const auto& entry : sftp.list(utf8(remote))) {
        // Match SFTP filename bytes before decoding entries that will be saved on Windows.
        if (pattern && (entry.name.starts_with('.') || !star_matches(*pattern, entry.name))) {
            continue;
        }
        const auto name = from_utf8(entry.name);
        const std::wstring child = std::wstring(remote) + (remote.ends_with(L'/') ? L"" : L"/") + name;
        if (plan.items.size() + plan.skipped.size() == batch_limit) {
            throw std::runtime_error("The batch download exceeds the entry limit");
        }
        if (entry.type == SftpEntry::Type::other) {
            plan.skipped.push_back({child, "not a regular file or directory"});
            continue;
        }
        if (!windows_file_name(name)) {
            throw std::runtime_error("Remote entry cannot be saved with its original Windows name: "
                                     + display_remote_directory(utf8(child)));
        }
        const auto output = relative / name;
        const bool directory = entry.type == SftpEntry::Type::directory;
        plan.items.push_back({child, output, directory});
        if (directory) {
            list_batch(sftp, child, output, std::nullopt, plan, depth + 1);
        }
    }
}

std::optional<std::wstring_view> first_non_directory(SftpDirectory& sftp, std::wstring_view path)
{
    // A trailing slash can make even LSTAT follow a link. Check bare prefixes before opening a directory.
    for (std::size_t start = 1; start < path.size();) {
        const auto end = path.find(L'/', start);
        if (end != start) {
            const auto prefix = path.substr(0, end);
            if (sftp.entry_type(utf8(prefix)) != SftpEntry::Type::directory) {
                return prefix;
            }
        }
        if (end == path.npos) {
            break;
        }
        start = end + 1;
    }
    return std::nullopt;
}

bool matches_local_kind(const fs::path& path, bool directory)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return false;
        }
        throw_windows_error("Reading batch destination", error);
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        || bool(attributes & FILE_ATTRIBUTE_DIRECTORY) != directory) {
        throw std::runtime_error("Conflicting destination: " + display_remote_directory(utf8(path.native())));
    }
    return true;
}

bool batch_download(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop,
                    std::wstring remote, ScpResult& result)
{
    const bool whole_directory = remote.ends_with(L'/');
    while (remote.size() > 1 && remote.ends_with(L'/')) {
        remote.pop_back();
    }
    const auto separator = remote.rfind(L'/');
    const auto leaf = std::wstring_view(remote).substr(separator + 1);
    const auto parent = std::wstring_view(remote).substr(0, separator + 1);
    if (parent.find(L'*') != parent.npos || (whole_directory && !windows_file_name(leaf))) {
        throw std::runtime_error("Enter a named directory ending with /, or use * in the final path component");
    }

    BatchDownload plan;
    terminal.write("\r\nESSH listing remote files... (Ctrl+C cancels)\r\n");
    {
        SftpDirectory sftp(shell, stop, terminal.cancel_download);
        const auto directory = whole_directory ? std::wstring_view(remote) : parent;
        if (const auto skipped = first_non_directory(sftp, directory)) {
            plan.skipped.push_back({std::wstring(*skipped), "not a regular directory"});
        } else if (whole_directory) {
            const fs::path output(leaf);
            plan.items.push_back({remote, output, true});
            list_batch(sftp, remote, output, std::nullopt, plan);
        } else {
            list_batch(sftp, parent, {}, utf8(leaf), plan);
        }
    }
    std::string skipped_summary;
    for (const auto& skipped : plan.skipped) {
        skipped_summary += "  Skip (";
        skipped_summary += skipped.reason;
        skipped_summary += "): " + display_remote_directory(utf8(skipped.path)) + "\r\n";
    }
    if (plan.items.empty()) {
        terminal.write(skipped_summary);
        throw std::runtime_error("No matching files or directories");
    }

    const auto input = terminal.read_line("Local folder (Enter saves in Windows Downloads): ");
    if (!input || stop.stop_requested()) {
        return false;
    }
    const auto destination = input->empty() ? downloads_folder() : local_path(*input);
    if (!fs::is_directory(destination)) {
        throw std::runtime_error("Batch downloads require an existing local folder");
    }
    const auto insensitive = [](const std::wstring& left, const std::wstring& right) {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    };
    std::set<std::wstring, decltype(insensitive)> destinations(insensitive);
    std::string summary = "\r\nESSH batch download\r\n";
    for (auto& item : plan.items) {
        const auto output = destination / item.relative;
        if (!destinations.insert(output.native()).second) {
            throw std::runtime_error("Remote names conflict on Windows: " + display_remote_directory(utf8(output.native())));
        }
        const bool exists = matches_local_kind(output, item.directory);
        item.replace = exists && !item.directory;
        summary += "  " + display_remote_directory(utf8(item.remote))
            + (item.directory ? "/ -> " : " -> ") + display_remote_directory(utf8(output.native()))
            + (item.replace ? " (overwrite)\r\n" : "\r\n");
    }
    terminal.write(summary + skipped_summary);
    terminal.discard_input();
    const auto answer = terminal.read_line("Proceed with batch? [y/N] ");
    if (answer != L"y" && answer != L"Y") {
        return false;
    }

    for (const auto& item : plan.items) {
        if (stop.stop_requested() || (terminal.cancel_download && terminal.cancel_download())) {
            result = {ERROR_CANCELLED, {}};
            return true;
        }
        auto checked = destination;
        for (const auto& component : item.relative.parent_path()) {
            checked /= component;
            if (!matches_local_kind(checked, true)) {
                throw std::runtime_error("A batch destination folder is unavailable");
            }
        }
        const auto output = destination / item.relative;
        const bool exists = matches_local_kind(output, item.directory);
        if (item.directory) {
            fs::create_directory(output);
        } else {
            if (exists && !item.replace) {
                throw std::runtime_error("A batch destination file appeared after confirmation");
            }
            terminal.write("\r\n  " + display_remote_directory(utf8(item.remote)) + "\r\n");
            result = download_one(shell, terminal, stop, item.remote, output, item.replace);
            if (result.exit_code != 0) {
                return true;
            }
        }
    }
    return true;
}

class DownloadCompletion {
public:
    DownloadCompletion(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop)
        : shell_(shell), terminal_(terminal), stop_(stop) {}

    const std::optional<std::string>& current_directory() const { return current_directory_; }

    std::optional<PathCompletion> complete(std::wstring_view path, std::size_t cursor, bool list_matches)
    {
        // An existing wildcard is already a batch download expression.
        if (path.find(L'*') != path.npos) {
            return PathCompletion{};
        }
        const auto before_cursor = path.substr(0, cursor);
        const auto start = before_cursor.rfind(L'/') + 1;
        const auto end = path.find(L'/', cursor);
        const auto prefix = before_cursor.substr(start);
        const auto tail = path.substr(cursor, end == path.npos ? end : end - cursor);
        try {
            auto parent = std::wstring(path.substr(0, start));
            if (!parent.starts_with(L'/')) {
                if (!current_directory_) {
                    current_directory_ = terminal_.query_directory(true);
                }
                if (!current_directory_) {
                    return PathCompletion{{},
                        "ESSH: Current remote directory unavailable. Enter an absolute path to complete it.\r\n"};
                }
                parent = in_remote_directory(*current_directory_, parent);
            }
            const auto directory = utf8(parent);
            if (!sftp_) {
                sftp_.emplace(shell_, stop_, terminal_.cancel_completion);
            }
            if (directory != listed_directory_) {
                entries_ = sftp_->list(directory);
                listed_directory_ = directory;
            }
            return match(prefix, tail, end != path.npos, list_matches);
        } catch (const std::system_error& error) {
            if (error.code().value() == ERROR_CANCELLED) {
                return std::nullopt;
            }
            return unavailable(error.what());
        } catch (const std::exception& error) {
            return unavailable(error.what());
        }
    }

private:
    PathCompletion unavailable(std::string_view detail)
    {
        sftp_.reset();
        listed_directory_.clear();
        entries_.clear();
        return {{}, "ESSH: Remote path completion failed: " + display_remote_directory(detail) + "\r\n"};
    }

    PathCompletion match(std::wstring_view prefix, std::wstring_view tail, bool followed_by_slash, bool list_matches)
        const
    {
        struct Match {
            std::wstring name;
            bool directory;
        };
        const auto encoded_prefix = utf8(prefix);
        const auto encoded_tail = utf8(tail);
        std::vector<Match> matches;
        for (const auto& entry : entries_) {
            const bool directory = entry.type == SftpEntry::Type::directory;
            if ((!directory && (followed_by_slash || entry.type != SftpEntry::Type::file))
                || (entry.name.starts_with('.') && !prefix.starts_with(L'.') && !tail.starts_with(L'.'))
                || !entry.name.starts_with(encoded_prefix) || !entry.name.ends_with(encoded_tail)
                || entry.name.find('*') != entry.name.npos) {
                continue;
            }
            std::wstring name;
            try {
                name = from_utf8(entry.name);
            } catch (const std::system_error& error) {
                if (error.code().value() == ERROR_NO_UNICODE_TRANSLATION) {
                    continue;
                }
                throw;
            }
            if (name.size() >= prefix.size() + tail.size() && !std::ranges::any_of(name, [](wchar_t character) {
                return character < L' ' || (character >= 0x7f && character <= 0x9f);
            })) {
                matches.push_back({std::move(name), directory});
            }
        }
        if (matches.empty()) {
            return {{}, "ESSH: No matching remote paths.\r\n"};
        }
        if (matches.size() > 1 && list_matches) {
            constexpr std::size_t display_limit = 50;
            std::string message = "ESSH remote matches:\r\n";
            for (std::size_t index = 0; index < std::min(matches.size(), display_limit); ++index) {
                const auto& candidate = matches[index];
                message += "  " + utf8(candidate.name) + (candidate.directory ? "/\r\n" : "\r\n");
            }
            if (matches.size() > display_limit) {
                message += "  Showing 50 of " + std::to_string(matches.size()) + " matches. Type more to narrow the list.\r\n";
            }
            return {{}, std::move(message), true};
        }

        const auto addition = [&](const Match& candidate) {
            return std::wstring_view(candidate.name).substr(prefix.size(),
                candidate.name.size() - prefix.size() - tail.size());
        };
        auto shared = addition(matches.front());
        for (const auto& candidate : matches) {
            const auto next = addition(candidate);
            const auto common = std::ranges::mismatch(shared, next).in1;
            shared = shared.substr(0, common - shared.begin());
        }
        if (!shared.empty() && shared.back() >= 0xd800 && shared.back() <= 0xdbff) {
            shared.remove_suffix(1);
        }
        std::wstring completed(shared);
        if (matches.size() == 1 && matches.front().directory && tail.empty() && !followed_by_slash) {
            completed += L'/';
        }
        return {std::move(completed), {}, matches.size() > 1};
    }

    const SshShell& shell_;
    const TransferTerminal& terminal_;
    std::stop_token stop_;
    std::optional<std::string> current_directory_;
    std::optional<SftpDirectory> sftp_;
    std::string listed_directory_;
    std::vector<SftpEntry> entries_;
};

std::optional<std::wstring> read_download_path(const SshShell& shell, const TransferTerminal& terminal,
                                                std::stop_token stop)
{
    DownloadCompletion completion(shell, terminal, stop);
    const CompletePath complete = [&](std::wstring_view path, std::size_t cursor, bool list_matches) {
        return completion.complete(path, cursor, list_matches);
    };
    auto input = terminal.read_line("\r\nESSH download. Remote file, folder/ or wildcard (Enter cancels): ", complete);
    if (!input || input->empty()) {
        return std::nullopt;
    }
    return remote_path(terminal, std::move(*input), false, completion.current_directory(), complete);
}

bool download_file(const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop, ScpResult& result)
{
    auto remote = read_download_path(shell, terminal, stop);
    if (!remote) {
        return false;
    }
    if (remote->ends_with(L'/') || remote->find(L'*') != remote->npos) {
        return batch_download(shell, terminal, stop, std::move(*remote), result);
    }
    const auto name = remote->substr(remote->rfind(L'/') + 1);
    if (name.empty() || name == L"." || name == L"..") {
        throw std::runtime_error("Enter the name of a single remote file");
    }
    const bool default_name = windows_file_name(name);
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
    result = download_one(shell, terminal, stop, *remote, destination, replace);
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
    } catch (const std::system_error& error) {
        if (!stop.stop_requested()) {
            terminal.write(error.code().value() == ERROR_CANCELLED ? "ESSH transfer cancelled.\r\n"
                : "ESSH transfer failed: " + display_remote_directory(error.what()) + "\r\n");
        }
    } catch (const std::exception& error) {
        if (!stop.stop_requested()) {
            terminal.write("ESSH transfer failed: " + display_remote_directory(error.what()) + "\r\n");
        }
    }
}

} // namespace essh::platform::windows
