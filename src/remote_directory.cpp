#include "remote_directory.hpp"

#include <utility>

namespace essh {
namespace {

constexpr std::string_view osc_directory = "\x1b]7;";
constexpr std::size_t max_report_size = 16 * 1024;

int hex_digit(char byte)
{
    if (byte >= '0' && byte <= '9') {
        return byte - '0';
    }
    if (byte >= 'A' && byte <= 'F') {
        return byte - 'A' + 10;
    }
    if (byte >= 'a' && byte <= 'f') {
        return byte - 'a' + 10;
    }
    return -1;
}

std::optional<std::string> decode_directory(std::string_view uri)
{
    constexpr std::string_view scheme = "file://";
    if (!uri.starts_with(scheme)) {
        return std::nullopt;
    }
    uri.remove_prefix(scheme.size());
    const auto slash = uri.find('/');
    const auto authority = uri.substr(0, slash);
    if (slash == uri.npos || authority.find_first_of(" ?#@\\") != authority.npos) {
        return std::nullopt;
    }

    const auto path = uri.substr(slash);
    std::string decoded;
    decoded.reserve(path.size());
    for (std::size_t index = 0; index < path.size(); ++index) {
        const auto byte = static_cast<unsigned char>(path[index]);
        if (byte == '%') {
            if (path.size() - index < 3) {
                return std::nullopt;
            }
            const int high = hex_digit(path[index + 1]);
            const int low = hex_digit(path[index + 2]);
            if (high < 0 || low < 0 || (high == 0 && low == 0)) {
                return std::nullopt;
            }
            decoded += static_cast<char>((high << 4) | low);
            index += 2;
        } else {
            if (byte <= 0x20 || byte >= 0x7f || byte == '?' || byte == '#' || byte == '\\') {
                return std::nullopt;
            }
            decoded += static_cast<char>(byte);
        }
    }
    return decoded;
}

void append_escaped_byte(std::string& text, unsigned char byte)
{
    constexpr std::string_view hex = "0123456789ABCDEF";
    text += "\\x";
    text += hex[byte >> 4];
    text += hex[byte & 0x0f];
}

} // namespace

void DirectoryReports::finish_report(DirectoryReportResult& result)
{
    if (!oversized_) {
        auto directory = decode_directory(report_);
        if (directory) {
            result.directory = std::move(directory);
        }
    }
    report_.clear();
    oversized_ = false;
    state_ = State::text;
}

void DirectoryReports::append(std::string_view bytes, DirectoryReportResult& result)
{
    for (const char byte : bytes) {
        if (state_ == State::report_escape) {
            if (byte == '\\') {
                finish_report(result);
                continue;
            }
            // An Escape outside the terminator begins a new terminal sequence.
            finish(result);
            prefix_length_ = 1;
        } else if (state_ == State::report) {
            if (byte == '\a') {
                finish_report(result);
                continue;
            }
            if (byte == '\x1b') {
                state_ = State::report_escape;
                continue;
            }
            if (static_cast<unsigned char>(byte) >= 0x20) {
                if (report_.size() < max_report_size) {
                    report_ += byte;
                } else {
                    oversized_ = true;
                }
                continue;
            }
            // Recover from an unterminated report when normal terminal output resumes.
            finish(result);
        }

        if (byte == osc_directory[prefix_length_]) {
            if (++prefix_length_ == osc_directory.size()) {
                prefix_length_ = 0;
                state_ = State::report;
            }
            continue;
        }
        result.visible.append(osc_directory.substr(0, prefix_length_));
        prefix_length_ = byte == osc_directory.front() ? 1 : 0;
        if (prefix_length_ == 0) {
            result.visible += byte;
        }
    }
}

void DirectoryReports::finish(DirectoryReportResult& result)
{
    result.visible.append(osc_directory.substr(0, prefix_length_));
    prefix_length_ = 0;
    report_.clear();
    oversized_ = false;
    state_ = State::text;
}

std::string display_remote_directory(std::string_view directory)
{
    std::string visible;
    visible.reserve(directory.size());
    for (std::size_t index = 0; index < directory.size(); ++index) {
        const auto byte = static_cast<unsigned char>(directory[index]);
        if (byte == 0xc2 && index + 1 < directory.size()) {
            const auto continuation = static_cast<unsigned char>(directory[index + 1]);
            if (continuation >= 0x80 && continuation <= 0x9f) {
                append_escaped_byte(visible, byte);
                append_escaped_byte(visible, continuation);
                ++index;
                continue;
            }
        }
        if (byte < 0x20 || byte == 0x7f) {
            append_escaped_byte(visible, byte);
        } else {
            visible += static_cast<char>(byte);
        }
    }
    return visible;
}

} // namespace essh
