#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace essh {

enum class LocalCommand { help, remote_directory, upload, download };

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

} // namespace essh
