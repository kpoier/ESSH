#pragma once

#include "../../ssh_mode.hpp"
#include "process.hpp"

#include <functional>
#include <vector>

namespace essh::platform::windows {

struct SftpEntry {
    enum class Type { file, directory, other };
    std::string name;
    Type type;
};

class SftpDirectory {
public:
    SftpDirectory(const SshShell& shell, std::stop_token stop, const std::function<bool()>& cancelled);
    SftpEntry::Type entry_type(std::string_view path);
    std::vector<SftpEntry> list(std::string_view path);

private:
    void send(std::string_view payload);
    std::string receive();
    std::string request(unsigned char type, std::string_view argument);

    SftpSubsystem sftp_;
    std::stop_token stop_;
    const std::function<bool()>& cancelled_;
    std::uint32_t next_id_ = 0;
};

} // namespace essh::platform::windows
