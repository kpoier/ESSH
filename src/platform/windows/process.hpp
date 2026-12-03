#pragma once

#include "win32.hpp"

#include <cstdint>
#include <string_view>

namespace essh::platform::windows {

inline constexpr std::wstring_view console_mode_probe_argument = L"--essh-probe-console-mode";

[[nodiscard]] std::uint32_t run_system_ssh();
[[nodiscard]] UniqueHandle start_ssh_in_pseudoconsole(HPCON pseudoconsole, std::string_view directory_authority);
[[nodiscard]] UniqueHandle start_console_mode_probe(HPCON pseudoconsole);
int run_console_mode_probe();
[[nodiscard]] std::uint32_t wait_for_ssh(HANDLE process);

} // namespace essh::platform::windows
