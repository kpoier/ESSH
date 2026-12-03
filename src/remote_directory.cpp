#include "remote_directory.hpp"

#include <algorithm>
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

std::optional<DirectoryReport> decode_directory(std::string_view uri)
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
    return DirectoryReport{std::string(authority), std::move(decoded)};
}

void append_escaped_byte(std::string& text, unsigned char byte)
{
    constexpr std::string_view hex = "0123456789ABCDEF";
    text += "\\x";
    text += hex[byte >> 4];
    text += hex[byte & 0x0f];
}

} // namespace

DirectoryReports::DirectoryReports(std::string_view authority)
    : prefix_(std::string(osc_directory) + "file://" + std::string(authority) + '/')
{
}

void DirectoryReports::finish_report(DirectoryReportResult& result)
{
    if (!oversized_) {
        auto directory = decode_directory(report_);
        if (directory) {
            directory->visible_offset = result.visible.size();
            result.reports.push_back(std::move(*directory));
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

        if (byte == prefix_[prefix_length_]) {
            if (++prefix_length_ == prefix_.size()) {
                prefix_length_ = 0;
                report_.assign(std::string_view(prefix_).substr(osc_directory.size()));
                state_ = State::report;
            }
            continue;
        }
        result.visible.append(std::string_view(prefix_).substr(0, prefix_length_));
        prefix_length_ = byte == prefix_.front() ? 1 : 0;
        if (prefix_length_ == 0) {
            result.visible += byte;
        }
    }
}

void DirectoryReports::finish(DirectoryReportResult& result)
{
    result.visible.append(std::string_view(prefix_).substr(0, prefix_length_));
    prefix_length_ = 0;
    report_.clear();
    oversized_ = false;
    state_ = State::text;
}

bool looks_like_bash_prompt(std::wstring_view line)
{
    const auto last = line.find_last_not_of(L" \t");
    if (last == line.npos || (line[last] != L'$' && line[last] != L'#')) {
        return false;
    }
    line = line.substr(0, last);
    const auto at = line.find(L'@');
    const auto colon = line.find(L':');
    if (at == line.npos || at == 0 || colon == line.npos || colon <= at + 1 || colon + 1 == line.size()) {
        return false;
    }
    const auto identifier = [](wchar_t character) {
        return (character >= L'a' && character <= L'z') || (character >= L'A' && character <= L'Z')
            || (character >= L'0' && character <= L'9') || character == L'_' || character == L'-' || character == L'.';
    };
    return std::ranges::all_of(line.substr(0, at), identifier)
        && std::ranges::all_of(line.substr(at + 1, colon - at - 1), identifier)
        && (line[colon + 1] == L'/' || line[colon + 1] == L'~');
}

void DirectoryQuery::cancel()
{
    deadline_.reset();
    prompt_ready_ = false;
}

DirectoryQuery::Request DirectoryQuery::start(Clock::time_point now)
{
    if (deadline_) {
        return Request::pending;
    }
    if (!prompt_ready_) {
        return Request::awaiting_prompt;
    }
    deadline_ = now + std::chrono::seconds(3);
    return Request::send;
}

std::optional<std::string_view> DirectoryQuery::receive(std::string_view path)
{
    if (deadline_ && (path.starts_with("/cwd/") || path == "/unavailable")) {
        cancel();
        return path == "/unavailable" ? std::string_view{} : path.substr(4);
    }
    return std::nullopt;
}

bool DirectoryQuery::expire(Clock::time_point now)
{
    if (!deadline_ || now < *deadline_) {
        return false;
    }
    cancel();
    return true;
}

void DirectoryEchoTail::start(std::string command)
{
    if (command.ends_with('\r')) {
        command.pop_back();
    }
    command_ = std::move(command);
    buffered_.clear();
    line_.clear();
    state_ = State::text;
}

std::string_view DirectoryEchoTail::candidate() const
{
    std::string_view text = line_;
    // Readline marks the left edge of a horizontally truncated line with '<'.
    if (text.starts_with('<')) {
        text.remove_prefix(1);
    }
    const auto end = text.find_last_not_of(' ');
    return end == text.npos ? std::string_view{} : text.substr(0, end + 1);
}

void DirectoryEchoTail::finish(std::string& visible)
{
    visible.append(buffered_);
    start({});
}

void DirectoryEchoTail::append(std::string_view bytes, std::string& visible)
{
    constexpr std::size_t buffer_limit = 4096;
    constexpr std::size_t minimum_echo_length = 4;
    std::size_t index = 0;
    for (; index < bytes.size() && active(); ++index) {
        const auto byte = static_cast<unsigned char>(bytes[index]);
        buffered_ += static_cast<char>(byte);
        if (buffered_.size() >= buffer_limit) {
            finish(visible);
        } else if (state_ == State::escape) {
            if (byte == '[') {
                state_ = State::csi;
            } else {
                finish(visible);
            }
        } else if (state_ == State::csi) {
            if (byte >= 0x40 && byte <= 0x7e) {
                state_ = State::text;
            } else if (byte < 0x20 || byte > 0x3f) {
                finish(visible);
            }
        } else if (byte == '\x1b') {
            state_ = State::escape;
        } else if (byte == '\n') {
            const auto text = candidate();
            if (text.empty()) {
                visible.append(buffered_);
                buffered_.clear();
                line_.clear();
            } else if (text.size() >= minimum_echo_length && command_.ends_with(text)) {
                start({});
            } else {
                finish(visible);
            }
        } else if (byte >= 0x20 && byte < 0x7f) {
            line_ += static_cast<char>(byte);
            if (command_.find(candidate()) == std::string::npos) {
                finish(visible);
            }
        } else if (byte != '\r') {
            finish(visible);
        }
    }
    visible.append(bytes.substr(index));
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
