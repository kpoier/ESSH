#include "platform/windows/known_folders.hpp"
#include "platform/windows/process.hpp"
#include "platform/windows/sftp_directory.hpp"
#include "platform/windows/transfer.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>
#include <vector>

using namespace essh::platform::windows;
namespace fs = std::filesystem;
static int calls;
static std::wstring sent;
static fs::path configured_downloads;
static std::vector<SftpEntry> test_listing;
static std::vector<std::string> listed_directories;

SftpDirectory::SftpDirectory(const essh::SshShell&, std::stop_token stop, const std::function<bool()>& cancelled)
    : stop_(stop), cancelled_(cancelled) {}

SftpEntry::Type SftpDirectory::entry_type(std::string_view path)
{
    return path == "/remote/link" ? SftpEntry::Type::other : SftpEntry::Type::directory;
}

std::vector<SftpEntry> SftpDirectory::list(std::string_view path)
{
    listed_directories.emplace_back(path);
    if (path == "/missing/") {
        throw std::runtime_error("Missing test directory");
    }
    return path == "/remote/" ? test_listing : std::vector<SftpEntry>{};
}

fs::path essh::platform::windows::downloads_folder()
{
    return configured_downloads;
}

ScpResult essh::platform::windows::run_system_scp(std::span<const std::wstring>, std::wstring_view source,
                                                  std::wstring_view destination, std::stop_token,
                                                  const std::function<bool()>& cancel_download)
{
    ++calls;
    sent = source;
    if (cancel_download) {
        std::ofstream{fs::path(destination)} << "downloaded";
        if (cancel_download()) {
            return {ERROR_CANCELLED, {}};
        }
    }
    return {};
}

bool check_download(const fs::path& directory, std::wstring local, std::wstring answer, bool interrupt,
                    int expected_calls, std::string_view expected_status)
{
    std::vector<std::wstring> replies{L"/remote/source.iso", std::move(local), std::move(answer)};
    std::string output;
    std::size_t prompts = 0;
    calls = 0;
    const TransferTerminal terminal{
        [&](std::string_view text) { output.append(text); },
        [&](std::string_view, const CompletePath&) { return replies.at(prompts++); },
        [] {},
        [](bool) { return std::optional<std::string>{}; },
        [interrupt] { return interrupt; }
    };
    run_transfer(false, {L"test", {}}, terminal, {});
    std::string content;
    std::ifstream{directory / L"source.iso"} >> content;
    const auto file_count = std::distance(fs::directory_iterator(directory), fs::directory_iterator{});
    if (prompts != 3 || calls != expected_calls || output.find(expected_status) == std::string::npos
        || content != (expected_status == "ESSH download complete." ? "downloaded" : "original")
        || file_count != 1) {
        std::cerr << "Unexpected download destination or cancellation: " << output << '\n';
        return false;
    }
    return true;
}

bool check_batch_rejected(const fs::path& directory, std::vector<SftpEntry> entries, std::string_view reason)
{
    test_listing = std::move(entries);
    const std::vector<std::wstring> replies{L"/remote/*", directory.native(), L"y"};
    std::size_t prompts = 0;
    std::string output;
    calls = 0;
    const TransferTerminal terminal{
        [&](std::string_view text) { output.append(text); },
        [&](std::string_view, const CompletePath&) { return replies.at(prompts++); },
        [] {},
        [](bool) { return std::optional<std::string>{}; },
        [] { return false; }
    };
    run_transfer(false, {L"test", {}}, terminal, {});
    if (calls != 0 || output.find(reason) == std::string::npos || !fs::is_empty(directory)) {
        std::cerr << "Batch transfer accepted an unsafe name: " << output << '\n';
        return false;
    }
    return true;
}

bool check_batch_ignores_unmatched_invalid_utf8(const fs::path& directory)
{
    using Type = SftpEntry::Type;
    test_listing = {{"bad\xff.bin", Type::file}, {"good.txt", Type::file}};
    std::size_t prompts = 0;
    const std::vector<std::wstring> replies{L"/remote/*.txt", directory.native(), L"y"};
    std::string output;
    const TransferTerminal terminal{
        [&](std::string_view text) { output.append(text); },
        [&](std::string_view, const CompletePath&) { return replies.at(prompts++); },
        [] {},
        [](bool) { return std::optional<std::string>{}; },
        [] { return false; }
    };
    calls = 0;
    run_transfer(false, {L"test", {}}, terminal, {});
    const auto downloaded = directory / L"good.txt";
    const bool success = calls == 1 && sent == L"scp://test//remote/good.txt"
        && output.find("ESSH download complete.") != output.npos && fs::is_regular_file(downloaded);
    fs::remove(downloaded);
    if (!success) {
        std::cerr << "Unmatched invalid UTF-8 filename interrupted the batch: " << output << '\n';
    }
    return success;
}

bool check_batch_skips_links()
{
    test_listing = {{"link", SftpEntry::Type::other}};
    for (const auto* path : {L"/remote/link/", L"/remote/link/child/", L"/remote/link/*", L"/remote/li*"}) {
        std::string output;
        int prompts = 0;
        const TransferTerminal terminal{
            [&](std::string_view text) { output.append(text); },
            [&](std::string_view, const CompletePath&) -> std::optional<std::wstring> {
                return ++prompts == 1 ? std::optional<std::wstring>(path) : std::nullopt;
            },
            [] {},
            [](bool) { return std::optional<std::string>{}; },
            [] { return false; }
        };
        listed_directories.clear();
        calls = 0;
        run_transfer(false, {L"test", {}}, terminal, {});
        const bool is_glob = std::wstring_view(path) == L"/remote/li*";
        if (prompts != 1 || calls != 0 || listed_directories.size() != std::size_t(is_glob)
            || output.find("Skip (") == output.npos || output.find(": /remote/link\r\n") == output.npos) {
            std::cerr << "Batch did not skip a symbolic link: " << output << '\n';
            return false;
        }
    }
    return true;
}

bool check_completion(const fs::path& local_file)
{
    using Type = SftpEntry::Type;
    test_listing = {{".hidden", Type::file}, {"backup-01.iso", Type::file}, {"backup-02.iso", Type::file},
                    {"folder name", Type::directory}, {"file.txt", Type::file}, {"link", Type::other},
                    {"star*.txt", Type::file}, {"bad\x1b.txt", Type::file}, {"bad\xff.txt", Type::file},
                    {"face\xf0\x9f\x98\x80.txt", Type::file}, {"face\xf0\x9f\x98\x81.txt", Type::file}};
    listed_directories.clear();
    int queries = 0;
    int prompts = 0;
    bool ok = true;
    std::string output;
    const TransferTerminal terminal{
        [&](std::string_view text) { output.append(text); },
        [&](std::string_view, const CompletePath& complete_path) -> std::optional<std::wstring> {
            ++prompts;
            if (prompts != 1) {
                ok &= !complete_path;
                return prompts == 2 ? local_file.native() : L"y";
            }
            if (!complete_path) {
                ok = false;
                return std::nullopt;
            }
            const auto complete = [&](std::wstring_view path, std::size_t cursor, bool list) {
                return complete_path(path, cursor, list).value();
            };
            const auto shared = complete(L"/remote/ba", 10, false);
            ok &= shared.suffix == L"ckup-0" && shared.message.empty() && shared.multiple_matches && queries == 0;
            const auto list = complete(L"/remote/backup-0", 16, true);
            ok &= list.suffix.empty() && list.message.find("backup-01.iso\r\n  backup-02.iso") != list.message.npos;
            ok &= complete(L"fol", 3, false).suffix == L"der name/";
            ok &= complete(L"fol/child", 3, false).suffix == L"der name";
            ok &= complete(L"fi.txt", 2, false).suffix == L"le";
            ok &= complete(L".", 1, false).suffix == L"hidden";
            ok &= complete(L"fac", 3, false).suffix == L"e";
            ok &= complete(L"fAc", 3, false).message.find("No matching") != std::string::npos;
            ok &= complete(L"bad", 3, false).message.find("No matching") != std::string::npos;
            ok &= complete(L"star", 4, false).message.find("No matching") != std::string::npos;
            ok &= complete(L"link", 4, false).message.find("No matching") != std::string::npos;
            ok &= complete(L"*.iso", 5, false).message.empty();
            ok &= listed_directories == std::vector<std::string>{"/remote/"};
            ok &= complete(L"/missing/x", 10, false).message.find("Missing test directory") != std::string::npos;
            ok &= complete(L"file", 4, false).suffix == L".txt";
            return L"file.txt";
        },
        [] {},
        [&](bool editing) {
            ok &= editing;
            ++queries;
            return std::optional<std::string>{"/remote"};
        },
        [] { return false; },
        [] { return false; }
    };
    calls = 0;
    run_transfer(false, {L"test", {}}, terminal, {});
    if (!ok || queries != 1 || calls != 1 || sent != L"scp://test//remote/file.txt"
        || output.find("ESSH download complete.") == std::string::npos) {
        std::cerr << "Unexpected path completion flow: " << output << '\n';
        return false;
    }
    return true;
}

int main()
{
    const auto dir = fs::temp_directory_path() / (L"essh-upload-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(dir)) return 1;
    const auto plain = dir / L"plain.txt";
    const auto spaced = dir / L"\u4e2d\u6587 (1).txt";
    const auto leading_space = dir / L" leading.txt";
    std::ofstream{plain}.put('a');
    std::ofstream{spaced}.put('b');
    std::ofstream{leading_space}.put('c');
    const auto quoted = L"\"" + spaced.wstring() + L"\"";
    bool ok = true;
    auto check = [&](std::wstring input, int expected_prompts, std::wstring answer, const fs::path& expected) {
        std::vector<std::wstring> replies{input, L"/tmp", answer};
        size_t prompts = 0;
        bool discarded = false;
        calls = 0;
        TransferTerminal terminal{
            [](std::string_view) {},
            [&](std::string_view, const CompletePath&) { return replies.at(prompts++); },
            [&] { discarded = true; },
            [](bool) { return std::optional<std::string>{}; },
            {}
        };
        run_transfer(true, {L"test", {}}, terminal, {});
        if (prompts != expected_prompts || discarded != (expected_prompts == 3)
            || calls != int(!expected.empty()) || (calls && sent != expected.native())) {
            std::cerr << "Unexpected upload flow at prompt " << prompts << '\n';
            ok = false;
        }
    };
    check(plain.wstring(), 3, L"Y", plain);
    check(quoted + L" ", 3, L"y", spaced);
    check(spaced.wstring(), 3, L"", {});
    check(quoted, 3, L"N", {});
    check(dir.wstring(), 1, L"y", {});
    check(quoted + L" " + plain.wstring(), 1, L"y", {});
    check(plain.wstring() + L" " + plain.wstring(), 1, L"y", {});
    check(L" \t", 1, L"y", {});
    const auto original_directory = fs::current_path();
    fs::current_path(dir);
    check(leading_space.filename().wstring(), 3, L"y", leading_space);
    fs::current_path(original_directory);

    const auto downloads = dir / L"download folder";
    fs::create_directory(downloads);
    ok &= check_download(downloads, downloads.native() + L"\\", L"y", false, 1, "ESSH download complete.");
    std::ofstream{downloads / L"source.iso"} << "original";
    ok &= check_download(downloads, downloads.native(), L"n", false, 0, "ESSH transfer cancelled.");
    ok &= check_download(downloads, downloads.native(), L"y", true, 1, "ESSH transfer cancelled.");
    fs::remove(downloads / L"source.iso");
    fs::current_path(dir);
    configured_downloads = downloads;
    ok &= check_download(downloads, L"", L"y", false, 1, "ESSH download complete.");
    fs::remove(downloads / L"source.iso");
    fs::remove(downloads);
    const auto redirected = dir / L"redirected downloads";
    fs::create_directory(redirected);
    configured_downloads = redirected;
    ok &= check_download(redirected, L"", L"y", false, 1, "ESSH download complete.");
    ok &= !fs::exists(dir / L"source.iso");
    fs::current_path(original_directory);
    fs::remove(redirected / L"source.iso");
    using Type = SftpEntry::Type;
    ok &= check_batch_rejected(redirected, {{"case.txt", Type::file}, {"CASE.txt", Type::file}},
                               "Remote names conflict on Windows");
    ok &= check_batch_rejected(redirected, {{"safe/../escape.txt", Type::file}}, "cannot be saved");
    ok &= check_batch_rejected(redirected, {{"NUL.txt", Type::file}}, "cannot be saved");
    ok &= check_batch_ignores_unmatched_invalid_utf8(redirected);
    ok &= check_batch_skips_links();
    ok &= check_completion(redirected / L"tab.txt");
    fs::remove(redirected / L"tab.txt");
    fs::remove(redirected);

    fs::remove(plain);
    fs::remove(spaced);
    fs::remove(leading_space);
    fs::remove(dir);
    return ok ? 0 : 1;
}
