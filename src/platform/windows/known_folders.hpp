#pragma once

#include <filesystem>

namespace essh::platform::windows {

std::filesystem::path downloads_folder();
void open_downloads_folder();

} // namespace essh::platform::windows
