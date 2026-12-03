#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace essh {

struct DirectoryReport {
    std::string authority;
    std::string path;
};

struct DirectoryReportResult {
    std::string visible;
    std::vector<DirectoryReport> reports;
};

class DirectoryReports {
public:
    void append(std::string_view bytes, DirectoryReportResult& result);
    void finish(DirectoryReportResult& result);

private:
    enum class State { text, report, report_escape };
    void finish_report(DirectoryReportResult& result);

    State state_ = State::text;
    std::size_t prefix_length_ = 0;
    std::string report_;
    bool oversized_ = false;
};

class DirectoryQuery {
public:
    using Clock = std::chrono::steady_clock;
    enum class Request { send, awaiting_prompt, pending };

    void note_input() { prompt_ready_ = false; }
    Request start(Clock::time_point now);
    std::optional<std::string_view> receive(std::string_view path);
    bool expire(Clock::time_point now);

private:
    std::optional<Clock::time_point> deadline_;
    bool prompt_ready_ = false;
    bool timed_out_ = false;
};

std::string display_remote_directory(std::string_view directory);

} // namespace essh
