#pragma once

#include "win32.hpp"

#include <cstdint>

namespace essh::platform::windows {

[[nodiscard]] std::uint32_t run_system_ssh();
[[nodiscard]] UniqueHandle start_ssh_in_pseudoconsole(HPCON pseudoconsole);
[[nodiscard]] std::uint32_t wait_for_ssh(HANDLE process);

} // namespace essh::platform::windows
