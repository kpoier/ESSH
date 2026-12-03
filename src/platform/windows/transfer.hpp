#pragma once

#include "../../ssh_mode.hpp"
#include "win32.hpp"

#include <functional>
#include <stop_token>
#include <string_view>

namespace essh::platform::windows {

struct TransferTerminal {
    HANDLE input;
    std::function<void(std::string_view)> write;
    std::function<std::optional<std::string>()> query_directory;
};

void run_transfer(bool upload, const SshShell& shell, const TransferTerminal& terminal, std::stop_token stop);

} // namespace essh::platform::windows
