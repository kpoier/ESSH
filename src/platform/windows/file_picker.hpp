#pragma once

#include <optional>
#include <stop_token>
#include <string>

namespace essh::platform::windows {

[[nodiscard]] std::optional<std::wstring> choose_upload_file(std::stop_token stop);

} // namespace essh::platform::windows
