#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace essh {

struct SshShell {
    std::wstring transfer_host;
    std::vector<std::wstring> transfer_options;
};

std::optional<SshShell> parse_ssh_shell(std::span<wchar_t* const> arguments);

} // namespace essh
