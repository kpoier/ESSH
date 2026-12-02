#pragma once

#include <span>

namespace essh {

bool requests_ssh_shell(std::span<wchar_t* const> arguments);

} // namespace essh
