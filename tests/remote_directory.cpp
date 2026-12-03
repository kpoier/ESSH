#include "remote_directory.hpp"

#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

bool check(std::string_view name, std::initializer_list<std::string_view> chunks,
           std::string_view visible, std::optional<std::string_view> directory)
{
    essh::DirectoryReports reports;
    essh::DirectoryReportResult result;
    for (const auto chunk : chunks) {
        reports.append(chunk, result);
    }
    reports.finish(result);

    const auto reported = result.reports.empty() ? std::nullopt
        : std::optional<std::string_view>(result.reports.back().path);
    if (result.visible != visible || reported != directory) {
        std::cerr << name << ": unexpected visible text or directory\n";
        return false;
    }
    return true;
}

} // namespace

int main()
{
    bool success = true;
    success &= check("split OSC 7 with a UTF-8 path",
                     {"before\x1b", "]7", ";file://host/a%2", "0b/%E4%B8%AD%E6%96%87\x1b", "\\after"},
                     "beforeafter", "/a b/\xe4\xb8\xad\xe6\x96\x87");
    success &= check("latest valid report", {"\x1b]7;file:///one\a\x1b]7;file:///two\a"}, "", "/two");
    success &= check("root directory", {"\x1b]7;file:///\a"}, "", "/");
    success &= check("other terminal sequences unchanged",
                     {"\x1b]0;title\a\x1b[", "31mred\x1b[0m\x1b]70;other\a"},
                     "\x1b]0;title\a\x1b[31mred\x1b[0m\x1b]70;other\a", std::nullopt);
    success &= check("incomplete prefix left untouched", {"visible\x1b]7"}, "visible\x1b]7", std::nullopt);
    success &= check("incomplete report at EOF", {"visible\x1b]7;file:///partial"}, "visible", std::nullopt);
    success &= check("malformed URI leaves the last valid directory",
                     {"\x1b]7;file:///known\a", "\x1b]7;file://host/%QZ\a", "\x1b]7;file:///bad%00\a",
                      "\x1b]7;file://host\a", "\x1b]7;https://host/test\a", "\x1b]7;file:///missing%2\a"},
                     "", "/known");
    success &= check("recover from interrupted report",
                     {"\x1b]7;file:///broken\nvisible", "\x1b]7;file:///invalid\x1b", "]7;file:///valid\a"},
                     "\nvisible", "/valid");
    const std::string oversized(17 * 1024, 'a');
    success &= check("oversized report ignored",
                     {"\x1b]7;file:///", oversized, "\aafter\x1b]7;file:///valid\a"}, "after", "/valid");
    success &= check("percent encoding decodes once", {"\x1b]7;file:///a%2520%23%3F%27\a"}, "", "/a%20#?'");
    if (essh::display_remote_directory("/a\n\x1b\x7f\xc2\x9b/\xe4\xb8\xad") != "/a\\x0A\\x1B\\x7F\\xC2\\x9B/\xe4\xb8\xad") {
        std::cerr << "Control characters in a reported path were not escaped\n";
        success = false;
    }

    using Query = essh::DirectoryQuery;
    Query query;
    const auto now = Query::Clock::now();
    success &= query.start(now) == Query::Request::awaiting_prompt;
    success &= !query.receive("/ready");
    success &= !query.receive("/cwd/unsolicited");
    success &= query.start(now) == Query::Request::send;
    success &= query.start(now) == Query::Request::pending;
    success &= query.receive("/cwd/first") == "/first";
    query.note_input();
    success &= query.start(now) == Query::Request::awaiting_prompt;
    success &= !query.receive("/busy") && !query.receive("/ready");
    success &= query.start(now) == Query::Request::send;
    success &= query.expire(now + std::chrono::seconds(4));
    success &= !query.receive("/cwd/late");
    success &= !query.receive("/ready");
    success &= query.start(now) == Query::Request::send;
    success &= query.receive("/cwd/second") == "/second";

    essh::DirectoryReports reports;
    essh::DirectoryReportResult result;
    reports.append("\x1b]7;file://ordinary/path\a\x1b]7;file://essh-session/ready\a", result);
    success &= result.reports.size() == 2 && result.reports[0].authority == "ordinary"
        && result.reports[1].authority == "essh-session" && result.reports[1].path == "/ready";
    if (!success) {
        std::cerr << "Directory report or query lifecycle did not match expectations\n";
    }
    return success ? 0 : 1;
}
