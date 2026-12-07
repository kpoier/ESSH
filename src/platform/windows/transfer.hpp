#pragma once

#include "../../ssh_mode.hpp"
#include <functional>
#include <stop_token>
#include <string_view>

namespace essh::platform::windows {

struct PathCompletion {
    std::wstring suffix;
    std::string message;
    bool multiple_matches = false;
};

using CompletePath = std::function<std::optional<PathCompletion>(std::wstring_view, std::size_t, bool)>;

struct TransferTerminal {
    std::function<void(std::string_view)> write;
    std::function<std::optional<std::wstring>(std::string_view, const CompletePath&)> read_input;
    std::function<void()> discard_input;
    std::function<std::optional<std::string>(bool)> query_directory;
    std::function<bool()> cancel_download;
    std::function<bool()> cancel_completion;

    std::optional<std::wstring> read_line(std::string_view prompt, const CompletePath& complete = {}) const
    {
        return read_input(prompt, complete);
    }
};

void run_transfer(bool upload, const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop);

} // namespace essh::platform::windows
