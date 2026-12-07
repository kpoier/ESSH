#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace essh {

enum class LocalCommand { help, remote_directory, upload, download, local_downloads, local_shell };

struct EscapeInputResult {
    std::string forwarded;
    std::vector<LocalCommand> commands;
    bool forwarded_keystroke = false;
};

class EscapeInput {
public:
    void enable_shortcuts();
    void append(std::string_view bytes, EscapeInputResult& result);
    bool has_partial_key_sequence() const { return !key_sequence_.empty(); }
    void flush_partial_key_sequence(EscapeInputResult& result);

private:
    void accept_key(char character, std::string_view wire, EscapeInputResult& result);
    void forward_key_event(std::string_view wire, std::string& forwarded);
    void forward_pending(std::string& forwarded);

    std::string key_sequence_;
    std::string pending_tilde_;
    std::string intervening_events_;
    std::size_t paste_marker_length_ = 0;
    bool pasting_ = false;
    bool at_line_start_ = true;
    bool enabled_ = false;
};

class LocalLineInput {
public:
    enum class Result { unchanged, changed, submitted, cancelled, browse, complete };

    explicit LocalLineInput(bool single_file = false) : single_file_(single_file) {}
    Result append(wchar_t character);
    std::wstring_view text() const { return text_; }
    std::size_t cursor() const { return cursor_; }
    bool insert_completion(std::wstring_view suffix);
    std::wstring take_line();

private:
    enum class Key { left, right, home, end, erase, backspace };
    static constexpr std::size_t line_limit = 32767;

    Result accept(wchar_t character, unsigned repeat);
    Result edit(Key key);
    Result scan(wchar_t character, unsigned repeat, bool wire);
    Result finish_sequence(std::string_view sequence, char final, bool wire);

    std::wstring text_;
    std::size_t cursor_ = 0;
    std::string sequence_;
    std::string decoded_sequence_;
    wchar_t high_surrogate_ = 0;
    bool skip_lf_ = false;
    bool pasting_ = false;
    bool pasted_newline_ = false;
    bool single_file_ = false;
    bool multiline_source_ = false;
};

} // namespace essh
