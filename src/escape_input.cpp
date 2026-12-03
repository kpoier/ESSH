#include "escape_input.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>

namespace essh {
namespace {

constexpr std::size_t max_key_sequence = 64;
constexpr std::size_t max_intervening_events = 512;
constexpr unsigned vk_return = 0x0d;
constexpr unsigned vk_process_key = 0xe5;

bool decimal_digit(char byte)
{
    return byte >= '0' && byte <= '9';
}

bool cursor_position_report(std::string_view parameters)
{
    const auto separator = parameters.find(';');
    if (separator == parameters.npos) {
        return false;
    }
    const auto row = parameters.substr(0, separator);
    const auto column = parameters.substr(separator + 1);
    return !row.empty() && !column.empty() && std::ranges::all_of(row, decimal_digit)
        && std::ranges::all_of(column, decimal_digit);
}

struct Win32Key {
    unsigned virtual_key;
    unsigned character;
    unsigned control_state;
    unsigned repeat_count;
    bool down;
};

std::optional<Win32Key> win32_key(std::string_view parameters)
{
    // CSI Vk;Sc;Uc;Kd;Cs;Rc_ transports a Windows KEY_EVENT_RECORD.
    std::array<unsigned, 6> values{0, 0, 0, 0, 0, 1};
    for (std::size_t index = 0; index < values.size(); ++index) {
        const auto separator = parameters.find(';');
        const auto field = parameters.substr(0, separator);
        if (!field.empty()) {
            const auto result = std::from_chars(field.data(), field.data() + field.size(), values[index]);
            if (result.ec != std::errc{} || result.ptr != field.data() + field.size()) {
                return std::nullopt;
            }
        }
        if (separator == parameters.npos) {
            if (index < 3 || values[3] > 1) {
                return std::nullopt;
            }
            return Win32Key{values[0], values[2], values[4], values[5], values[3] == 1};
        }
        parameters.remove_prefix(separator + 1);
    }
    return std::nullopt;
}

bool non_character_key(unsigned key)
{
    return (key >= 0x10 && key <= 0x12) || (key >= 0xa0 && key <= 0xa5)
        || key == 0x14 || key == 0x90 || key == 0x91 || key == vk_process_key;
}

bool alt_key(unsigned key)
{
    return key == 0x12 || key == 0xa4 || key == 0xa5;
}

char key_character(const Win32Key& key)
{
    constexpr unsigned alt = 0x03;
    constexpr unsigned alt_gr = 0x09;
    if ((key.control_state & alt) != 0 && (key.control_state & alt_gr) != alt_gr) {
        return '\0';
    }
    if (key.virtual_key == vk_return && key.character == 0 && key.repeat_count != 0) {
        return '\r';
    }
    if (key.repeat_count != 1 || key.character > 0x7f) {
        return '\0';
    }
    return static_cast<char>(key.character);
}

std::optional<LocalCommand> local_command(char key)
{
    switch (key) {
    case 'h': return LocalCommand::help;
    case 'p': return LocalCommand::remote_directory;
    case 'u': return LocalCommand::upload;
    case 'd': return LocalCommand::download;
    default: return std::nullopt;
    }
}

} // namespace

void EscapeInput::enable_shortcuts()
{
    enabled_ = true;
    at_line_start_ = true;
}

void EscapeInput::accept_key(char byte, std::string_view wire, EscapeInputResult& result)
{
    if (!pending_tilde_.empty()) {
        if (const auto command = local_command(byte)) {
            pending_tilde_.clear();
            forward_pending(result.forwarded);
            at_line_start_ = true;
            result.commands.push_back(*command);
            return;
        }
    }
    forward_pending(result.forwarded);

    constexpr std::string_view paste_start = "\x1b[200~";
    constexpr std::string_view paste_end = "\x1b[201~";
    const auto marker = pasting_ ? paste_end : paste_start;
    if (byte == marker[paste_marker_length_]) {
        if (++paste_marker_length_ == marker.size()) {
            pasting_ = !pasting_;
            paste_marker_length_ = 0;
        }
    } else {
        paste_marker_length_ = byte == '\x1b' ? 1 : 0;
    }

    if (enabled_ && at_line_start_ && !pasting_ && byte == '~') {
        pending_tilde_.assign(wire);
        at_line_start_ = false;
        return;
    }

    at_line_start_ = byte == '\r' || byte == '\n';
    result.forwarded.append(wire);
    result.forwarded_keystroke = true;
}

void EscapeInput::forward_pending(std::string& forwarded)
{
    if (!pending_tilde_.empty() || !intervening_events_.empty()) {
        forwarded.append(pending_tilde_);
        forwarded.append(intervening_events_);
        pending_tilde_.clear();
        intervening_events_.clear();
    }
}

void EscapeInput::forward_key_event(std::string_view wire, std::string& forwarded)
{
    if (pending_tilde_.empty()) {
        forwarded.append(wire);
        return;
    }
    intervening_events_.append(wire);
    if (intervening_events_.size() >= max_intervening_events) {
        forward_pending(forwarded);
    }
}

void EscapeInput::flush_partial_key_sequence(EscapeInputResult& result)
{
    for (const char& byte : key_sequence_) {
        accept_key(byte, {&byte, 1}, result);
    }
    key_sequence_.clear();
}

void EscapeInput::append(std::string_view bytes, EscapeInputResult& result)
{
    for (const char byte : bytes) {
        if (key_sequence_.size() == 1 && byte == '[') {
            key_sequence_.push_back(byte);
            continue;
        }
        if (key_sequence_.size() >= 2) {
            if ((decimal_digit(byte) || byte == ';') && key_sequence_.size() < max_key_sequence) {
                key_sequence_.push_back(byte);
                continue;
            }
            if (byte == '_') {
                const auto key = win32_key(std::string_view(key_sequence_).substr(2));
                if (key.has_value()) {
                    key_sequence_.push_back(byte);
                    const bool alt_composition = alt_key(key->virtual_key) && key->character != 0;
                    if ((!key->down && !alt_composition) || (key->character == 0 && non_character_key(key->virtual_key))) {
                        forward_key_event(key_sequence_, result.forwarded);
                    } else {
                        accept_key(key_character(*key), key_sequence_, result);
                    }
                    key_sequence_.clear();
                    continue;
                }
            }
            const bool focus_report = key_sequence_.size() == 2 && (byte == 'I' || byte == 'O');
            if (focus_report || (byte == 'R' && cursor_position_report(std::string_view(key_sequence_).substr(2)))) {
                key_sequence_.push_back(byte);
                forward_key_event(key_sequence_, result.forwarded);
                key_sequence_.clear();
                continue;
            }
        }

        // Other VT sequences pass through as text. A lone Escape is also flushed by the reader.
        flush_partial_key_sequence(result);
        if (byte == '\x1b') {
            key_sequence_.push_back(byte);
        } else {
            accept_key(byte, {&byte, 1}, result);
        }
    }
}

} // namespace essh
