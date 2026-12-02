#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace essh {

class EscapeInput {
public:
    std::size_t append(std::string_view bytes, std::string& forwarded);
    bool has_partial_key_sequence() const { return !key_sequence_.empty(); }
    void flush_partial_key_sequence(std::string& forwarded);

private:
    std::size_t accept_key(char character, std::string_view wire, std::string& forwarded);
    void forward_key_event(std::string_view wire, std::string& forwarded);
    void forward_pending(std::string& forwarded);

    std::string key_sequence_;
    std::string pending_tilde_;
    std::string intervening_events_;
    std::size_t paste_marker_length_ = 0;
    bool pasting_ = false;
    bool at_line_start_ = true;
    bool previous_was_cr_ = false;
    bool enabled_ = false;
};

} // namespace essh
