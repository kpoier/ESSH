#include "sftp_directory.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>

namespace essh::platform::windows {
namespace {

constexpr std::size_t packet_limit = 256 * 1024;
constexpr std::size_t directory_entry_limit = 20000;
enum Packet : unsigned char {
    init = 1, version = 2, close_handle = 4, lstat = 7, open_dir = 11, read_dir = 12,
    status = 101, handle = 102, names = 104, attributes = 105
};

void append_number(std::string& buffer, std::uint32_t number)
{
    for (const auto shift : {24, 16, 8, 0}) {
        buffer.push_back(static_cast<char>((number >> shift) & 0xff));
    }
}

class PacketReader {
public:
    explicit PacketReader(std::string_view data) : data_(data) {}

    std::string_view take(std::size_t length)
    {
        if (length > data_.size()) {
            throw std::runtime_error("Truncated SFTP directory response");
        }
        const auto value = data_.substr(0, length);
        data_.remove_prefix(length);
        return value;
    }

    unsigned char byte() { return static_cast<unsigned char>(take(1).front()); }

    std::uint32_t number()
    {
        std::uint32_t result = 0;
        for (const unsigned char component : take(4)) {
            result = (result << 8) | component;
        }
        return result;
    }

    std::string_view string() { return take(number()); }

    SftpEntry::Type file_type()
    {
        const auto fields = number();
        if (fields & 1) {
            take(8); // size
        }
        if (fields & 2) {
            take(8); // numeric owner and group
        }
        auto type = SftpEntry::Type::other;
        if (fields & 4) {
            constexpr unsigned file_type_mask = 0170000;
            switch (number() & file_type_mask) {
            case 0100000: type = SftpEntry::Type::file; break;
            case 0040000: type = SftpEntry::Type::directory; break;
            }
        }
        if (fields & 8) {
            take(8); // access and modification times
        }
        if (fields & 0x80000000u) {
            const auto extensions = number();
            for (std::uint32_t index = 0; index < extensions; ++index) {
                string();
                string();
            }
        }
        return type;
    }

private:
    std::string_view data_;
};

} // namespace

SftpDirectory::SftpDirectory(const SshShell& shell, std::stop_token stop, const std::function<bool()>& cancelled)
    : sftp_(start_sftp_subsystem(shell.transfer_options, shell.transfer_host)), stop_(stop), cancelled_(cancelled)
{
    std::string greeting(1, init);
    append_number(greeting, 3);
    send(greeting);
    const auto response = receive();
    PacketReader packet(response);
    if (packet.byte() != version || packet.number() != 3) {
        throw std::runtime_error("SFTP server did not negotiate directory protocol version 3");
    }
}

void SftpDirectory::send(std::string_view payload)
{
    if (payload.size() > 60 * 1024) {
        throw std::runtime_error("SFTP directory request is too long");
    }
    std::string packet;
    append_number(packet, static_cast<std::uint32_t>(payload.size()));
    packet.append(payload);
    DWORD written = 0;
    if (!WriteFile(sftp_.input.get(), packet.data(), static_cast<DWORD>(packet.size()), &written, nullptr)
        || written != packet.size()) {
        throw std::runtime_error("Could not send a request to the SFTP subsystem");
    }
}

std::string SftpDirectory::receive()
{
    using Clock = std::chrono::steady_clock;
    const auto receive_bytes = [&](char* bytes, std::size_t remaining) {
        const auto deadline = Clock::now() + std::chrono::seconds(12);
        while (remaining != 0) {
            if (stop_.stop_requested() || (cancelled_ && cancelled_())) {
                throw_windows_error("Cancelling the SFTP directory listing", ERROR_CANCELLED);
            }
            DWORD available = 0;
            if (!PeekNamedPipe(sftp_.output.get(), nullptr, 0, nullptr, &available, nullptr)) {
                throw std::runtime_error("SFTP directory connection closed. Check the host and SSH authentication");
            }
            if (available == 0) {
                if (Clock::now() >= deadline) {
                    throw std::runtime_error("SFTP directory listing timed out");
                }
                Sleep(20);
                continue;
            }
            DWORD read = 0;
            if (!ReadFile(sftp_.output.get(), bytes, std::min(available, static_cast<DWORD>(remaining)),
                          &read, nullptr) || read == 0) {
                throw std::runtime_error("Could not read the SFTP directory response");
            }
            bytes += read;
            remaining -= read;
        }
    };
    std::array<char, 4> header{};
    receive_bytes(header.data(), header.size());
    const auto size = PacketReader({header.data(), header.size()}).number();
    if (size == 0 || size > packet_limit) {
        throw std::runtime_error("Invalid SFTP directory response length");
    }
    std::string packet(size, '\0');
    receive_bytes(packet.data(), packet.size());
    return packet;
}

std::string SftpDirectory::request(unsigned char type, std::string_view argument)
{
    const auto id = ++next_id_;
    std::string payload(1, static_cast<char>(type));
    append_number(payload, id);
    append_number(payload, static_cast<std::uint32_t>(argument.size()));
    payload.append(argument);
    send(payload);
    auto response = receive();
    PacketReader packet(response);
    packet.byte();
    if (packet.number() != id) {
        throw std::runtime_error("Unmatched SFTP directory response");
    }
    // Keep the type byte and remove the matched request ID for the directory reader.
    response.erase(1, 4);
    return response;
}

SftpEntry::Type SftpDirectory::entry_type(std::string_view path)
{
    const auto response = request(lstat, path);
    PacketReader packet(response);
    if (packet.byte() != attributes) {
        throw std::runtime_error("Could not read the remote directory attributes over SFTP");
    }
    return packet.file_type();
}

std::vector<SftpEntry> SftpDirectory::list(std::string_view path)
{
    const auto opened = request(open_dir, path);
    PacketReader open_response(opened);
    if (open_response.byte() != handle) {
        throw std::runtime_error("Could not open the remote directory over SFTP");
    }
    const auto token = open_response.string();
    std::vector<SftpEntry> entries;
    for (;;) {
        const auto data = request(read_dir, token);
        PacketReader packet(data);
        const auto type = packet.byte();
        if (type == status && packet.number() == 1) { // EOF
            break;
        }
        if (type != names) {
            throw std::runtime_error("Could not list the remote directory over SFTP");
        }
        const auto count = packet.number();
        if (count == 0 || count > directory_entry_limit - entries.size()) {
            throw std::runtime_error("Remote directory listing exceeded the entry limit");
        }
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto name = packet.string();
            packet.string(); // formatted listing, not used
            const auto file_type = packet.file_type();
            if (name != "." && name != "..") {
                if (name.empty() || name.find('/') != name.npos || name.find('\0') != name.npos) {
                    throw std::runtime_error("Invalid component in SFTP directory listing");
                }
                entries.push_back({std::string(name), file_type});
            }
        }
    }
    const auto closed = request(close_handle, token);
    PacketReader close_response(closed);
    if (close_response.byte() != status || close_response.number() != 0) {
        throw std::runtime_error("Could not close the SFTP directory");
    }
    std::ranges::sort(entries, {}, &SftpEntry::name);
    return entries;
}

} // namespace essh::platform::windows
