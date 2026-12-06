#pragma once

#include "../../ssh_mode.hpp"
#include <functional>
#include <stop_token>
#include <string_view>

namespace essh::platform::windows {

struct TransferTerminal {
    std::function<void(std::string_view)> write;
    std::function<std::optional<std::wstring>(std::string_view)> read_line;
    std::function<void()> discard_input;
    std::function<std::optional<std::string>()> query_directory;
    std::function<bool()> cancel_download;
};

void run_transfer(bool upload, const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop);

} // namespace essh::platform::windows
