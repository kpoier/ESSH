#pragma once

#include "../../ssh_mode.hpp"
#include <cstdint>

namespace essh::platform::windows {

std::uint32_t run_interactive_ssh(const SshShell& shell);

} // namespace essh::platform::windows
