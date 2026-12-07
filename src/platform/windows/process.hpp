#pragma once

#include "win32.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace essh::platform::windows {

inline constexpr std::wstring_view console_mode_probe_argument = L"--essh-probe-console-mode";

[[nodiscard]] std::uint32_t run_system_ssh();
void run_local_command_prompt(std::stop_token stop);
[[nodiscard]] UniqueHandle start_ssh_in_pseudoconsole(HPCON pseudoconsole);
[[nodiscard]] UniqueHandle start_console_mode_probe(HPCON pseudoconsole);
int run_console_mode_probe();
[[nodiscard]] std::uint32_t wait_for_ssh(HANDLE process);

struct ScpResult {
    DWORD exit_code;
    std::string diagnostics;
};

[[nodiscard]] ScpResult run_system_scp(std::span<const std::wstring> options,
                                      std::wstring_view source, std::wstring_view destination,
                                      std::stop_token stop,
                                      const std::function<bool()>& cancel_download = {});

struct SftpSubsystem {
    UniqueHandle job;
    UniqueHandle process;
    UniqueHandle input;
    UniqueHandle output;
};

[[nodiscard]] SftpSubsystem start_sftp_subsystem(std::span<const std::wstring> options, std::wstring_view host);

} // namespace essh::platform::windows
