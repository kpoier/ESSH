#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace essh {

struct DirectoryReportResult {
    std::string visible;
    std::optional<std::string> directory;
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

std::string display_remote_directory(std::string_view directory);

} // namespace essh
