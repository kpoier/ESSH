#include "escape_input.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <utility>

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
    case 'l': return LocalCommand::local_downloads;
    case 'c': return LocalCommand::local_shell;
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

namespace {

bool high_surrogate(wchar_t character)
{
    return character >= 0xd800 && character <= 0xdbff;
}

bool low_surrogate(wchar_t character)
{
    return character >= 0xdc00 && character <= 0xdfff;
}

} // namespace

LocalLineInput::Result LocalLineInput::append(wchar_t character)
{
    return scan(character, 1, true);
}

LocalLineInput::Result LocalLineInput::scan(wchar_t character, unsigned repeat, bool wire)
{
    // ConPTY can deliver VT sequences as individual Win32 Unicode key events.
    auto& sequence = wire ? sequence_ : decoded_sequence_;
    if (sequence.size() == 1 && (character == L'[' || character == L'O')) {
        sequence += static_cast<char>(character);
        return Result::unchanged;
    }
    if (sequence.size() >= 2 && character >= 0x20 && character <= 0x3f) {
        if (sequence.size() < max_key_sequence) {
            sequence += static_cast<char>(character);
        }
        return Result::unchanged;
    }
    if (sequence.size() >= 2 && character >= 0x40 && character <= 0x7e) {
        const std::string complete = std::exchange(sequence, {});
        return finish_sequence(complete, static_cast<char>(character), wire);
    }
    sequence.clear();
    if (character == L'\x1b') {
        sequence = "\x1b";
        return Result::unchanged;
    }
    return wire ? scan(character, repeat, false) : accept(character, repeat);
}

LocalLineInput::Result LocalLineInput::finish_sequence(std::string_view sequence, char final, bool wire)
{
    const auto parameters = sequence.substr(2);
    if (wire && sequence[1] == '[' && final == '_' && sequence.size() < max_key_sequence) {
        const auto key = win32_key(parameters);
        if (!key || (!key->down && !alt_key(key->virtual_key)) || key->repeat_count == 0) {
            return Result::unchanged;
        }
        if (key->virtual_key == vk_return) {
            return scan(L'\r', 1, false);
        }
        constexpr unsigned control = 0x0c;
        if (!pasting_ && key->virtual_key == 'C' && (key->control_state & control) != 0) {
            return Result::cancelled;
        }
        constexpr unsigned alt = 0x03;
        constexpr unsigned shift = 0x10;
        if (key->virtual_key == 0x09) {
            return (key->control_state & (control | alt | shift)) == 0 ? accept(L'\t', 1) : Result::unchanged;
        }
        if (key->virtual_key == 'O' && key->character == 0
            && (key->control_state & control) != 0 && (key->control_state & alt) == 0) {
            return accept(L'\x0f', 1);
        }
        if (key->character != 0 && key->character <= 0xffff) {
            return scan(static_cast<wchar_t>(key->character), key->repeat_count, false);
        }
        if (!pasting_) {
            switch (key->virtual_key) {
            case 0x08: return edit(Key::backspace);
            case 0x23: return edit(Key::end);
            case 0x24: return edit(Key::home);
            case 0x25: return edit(Key::left);
            case 0x27: return edit(Key::right);
            case 0x2e: return edit(Key::erase);
            }
        }
        return Result::unchanged;
    }
    if (final == '~' && (parameters == "200" || parameters == "201")) {
        pasting_ = parameters == "200";
        pasted_newline_ = false;
        return Result::unchanged;
    }
    if (pasting_) {
        return Result::unchanged;
    }
    switch (final) {
    case 'D': return edit(Key::left);
    case 'C': return edit(Key::right);
    case 'H': return edit(Key::home);
    case 'F': return edit(Key::end);
    case '~':
        if (parameters == "1" || parameters == "7") {
            return edit(Key::home);
        }
        if (parameters == "4" || parameters == "8") {
            return edit(Key::end);
        }
        if (parameters == "3") {
            return edit(Key::erase);
        }
        break;
    }
    return Result::unchanged;
}

LocalLineInput::Result LocalLineInput::accept(wchar_t character, unsigned repeat)
{
    const bool skip_lf = std::exchange(skip_lf_, false);
    if (character == L'\r' || character == L'\n') {
        if (pasting_) {
            pasted_newline_ = true;
            return Result::unchanged;
        }
        if (multiline_source_) {
            return Result::cancelled;
        }
        skip_lf_ = character == L'\r';
        return character == L'\n' && skip_lf ? Result::unchanged : Result::submitted;
    }
    if (character == L'\x03' && !pasting_) {
        return Result::cancelled;
    }
    if (character == L'\x0f' && single_file_ && !pasting_) {
        return Result::browse;
    }
    if (character == L'\t' && !pasting_) {
        return Result::complete;
    }
    if (pasted_newline_) {
        multiline_source_ |= single_file_;
        return Result::unchanged;
    }
    if ((character == L'\b' || character == 0x7f) && !pasting_) {
        const std::size_t original_size = text_.size();
        for (unsigned count = 0; count < repeat && cursor_ != 0; ++count) {
            edit(Key::backspace);
        }
        return text_.size() == original_size ? Result::unchanged : Result::changed;
    }
    if (character < L' ' || (character >= 0x7f && character <= 0x9f)) {
        return Result::unchanged;
    }

    const wchar_t high = std::exchange(high_surrogate_, L'\0');
    if (high_surrogate(character)) {
        high_surrogate_ = character;
        return Result::unchanged;
    }
    if (low_surrogate(character) && high == 0) {
        return Result::unchanged;
    }
    const bool pair = low_surrogate(character);
    const std::size_t count = std::min<std::size_t>(repeat, (line_limit - text_.size()) / (pair ? 2 : 1));
    if (count != repeat) {
        return Result::cancelled;
    }
    if (pair) {
        std::wstring pairs;
        pairs.reserve(count * 2);
        for (std::size_t index = 0; index < count; ++index) {
            pairs.append({high, character});
        }
        text_.insert(cursor_, pairs);
        cursor_ += pairs.size();
    } else {
        text_.insert(cursor_, count, character);
        cursor_ += count;
    }
    return Result::changed;
}

LocalLineInput::Result LocalLineInput::edit(Key key)
{
    auto previous = cursor_;
    if (previous > 0) {
        --previous;
        if (low_surrogate(text_[previous])) {
            --previous;
        }
    }
    auto next = cursor_;
    if (next < text_.size()) {
        next += high_surrogate(text_[next]) ? 2 : 1;
    }
    switch (key) {
    case Key::left: cursor_ = previous; break;
    case Key::right: cursor_ = next; break;
    case Key::home: cursor_ = 0; break;
    case Key::end: cursor_ = text_.size(); break;
    case Key::erase: text_.erase(cursor_, next - cursor_); break;
    case Key::backspace: text_.erase(previous, cursor_ - previous); cursor_ = previous; break;
    }
    return Result::changed;
}

std::wstring LocalLineInput::take_line()
{
    cursor_ = 0;
    high_surrogate_ = 0;
    single_file_ = false;
    return std::exchange(text_, {});
}

bool LocalLineInput::insert_completion(std::wstring_view suffix)
{
    if (suffix.size() > line_limit - text_.size()) {
        return false;
    }
    text_.insert(cursor_, suffix);
    cursor_ += suffix.size();
    return true;
}

} // namespace essh
