#include "platform/windows/process.hpp"
#include "platform/windows/transfer.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using namespace essh::platform::windows;
namespace fs = std::filesystem;
static int calls;
static std::wstring sent;

ScpResult essh::platform::windows::run_system_scp(std::span<const std::wstring>, std::wstring_view source,
                                                  std::wstring_view, std::stop_token)
{
    ++calls;
    sent = source;
    return {};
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
            [&](std::string_view) { return replies.at(prompts++); },
            [&] { discarded = true; },
            [] { return std::optional<std::string>{}; }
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
    fs::remove(plain);
    fs::remove(spaced);
    fs::remove(leading_space);
    fs::remove(dir);
    return ok ? 0 : 1;
}
