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
    std::size_t visible_offset = 0;
};

struct DirectoryReportResult {
    std::string visible;
    std::vector<DirectoryReport> reports;
};

class DirectoryReports {
public:
    explicit DirectoryReports(std::string_view authority);
    void append(std::string_view bytes, DirectoryReportResult& result);
    void finish(DirectoryReportResult& result);

private:
    enum class State { text, report, report_escape };
    void finish_report(DirectoryReportResult& result);

    State state_ = State::text;
    const std::string prefix_;
    std::size_t prefix_length_ = 0;
    std::string report_;
    bool oversized_ = false;
};

class DirectoryQuery {
public:
    using Clock = std::chrono::steady_clock;
    enum class Request { send, awaiting_prompt, pending };

    void note_prompt(bool ready) { prompt_ready_ = ready; }
    void cancel();
    Request start(Clock::time_point now);
    std::optional<std::string_view> receive(std::string_view path);
    bool expire(Clock::time_point now);
    bool pending() const { return deadline_.has_value(); }
    bool prompt_ready() const { return prompt_ready_; }

private:
    std::optional<Clock::time_point> deadline_;
    bool prompt_ready_ = false;
};

class DirectoryEchoTail {
public:
    void start(std::string command);
    void append(std::string_view bytes, std::string& visible);
    void finish(std::string& visible);
    bool active() const { return !command_.empty(); }

private:
    enum class State { text, escape, csi };
    std::string_view candidate() const;

    std::string command_;
    std::string buffered_;
    std::string line_;
    State state_ = State::text;
};

bool looks_like_bash_prompt(std::wstring_view line);
std::string display_remote_directory(std::string_view directory);

} // namespace essh
