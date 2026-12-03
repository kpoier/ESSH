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
    essh::DirectoryReports reports("essh-test");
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

bool check_echo_tail(std::string_view name, std::initializer_list<std::string_view> chunks,
                     std::string_view expected)
{
    essh::DirectoryEchoTail tail;
    tail.start(" (builtin eval $'printf \"%s\" \"$__essh_authority\" \"$encoded\"\\n')\r");
    std::string visible;
    for (const auto chunk : chunks) {
        tail.append(chunk, visible);
    }
    tail.finish(visible);
    if (visible != expected) {
        std::cerr << name << ": unexpected text after the directory reply\n";
        return false;
    }
    return true;
}

} // namespace

int main()
{
    bool success = true;
    success &= check("split OSC 7 with a UTF-8 path",
                     {"before\x1b", "]7", ";file://essh-test/a%2", "0b/%E4%B8%AD%E6%96%87\x1b", "\\after"},
                     "beforeafter", "/a b/\xe4\xb8\xad\xe6\x96\x87");
    success &= check("latest valid report", {"\x1b]7;file://essh-test/one\a\x1b]7;file://essh-test/two\a"}, "", "/two");
    success &= check("root directory", {"\x1b]7;file://essh-test/\a"}, "", "/");
    success &= check("other terminal sequences unchanged",
                     {"\x1b]0;title\a\x1b[", "31mred\x1b[0m\x1b]70;other\a\x1b]7;file://home/path\a"},
                     "\x1b]0;title\a\x1b[31mred\x1b[0m\x1b]70;other\a\x1b]7;file://home/path\a", std::nullopt);
    success &= check("incomplete prefix left untouched", {"visible\x1b]7"}, "visible\x1b]7", std::nullopt);
    success &= check("incomplete report at EOF", {"visible\x1b]7;file://essh-test/partial"}, "visible", std::nullopt);
    success &= check("malformed URI leaves the last valid directory",
                     {"\x1b]7;file://essh-test/known\a", "\x1b]7;file://essh-test/%QZ\a",
                      "\x1b]7;file://essh-test/bad%00\a", "\x1b]7;file://essh-test/missing%2\a"},
                     "", "/known");
    success &= check("recover from interrupted report",
                     {"\x1b]7;file://essh-test/broken\nvisible",
                      "\x1b]7;file://essh-test/invalid\x1b", "]7;file://essh-test/valid\a"},
                     "\nvisible", "/valid");
    const std::string oversized(17 * 1024, 'a');
    success &= check("oversized report ignored",
                     {"\x1b]7;file://essh-test/", oversized, "\aafter\x1b]7;file://essh-test/valid\a"}, "after", "/valid");
    success &= check("percent encoding decodes once", {"\x1b]7;file://essh-test/a%2520%23%3F%27\a"}, "", "/a%20#?'");
    if (essh::display_remote_directory("/a\n\x1b\x7f\xc2\x9b/\xe4\xb8\xad") != "/a\\x0A\\x1B\\x7F\\xC2\\x9B/\xe4\xb8\xad") {
        std::cerr << "Control characters in a reported path were not escaped\n";
        success = false;
    }

    using Query = essh::DirectoryQuery;
    Query query;
    const auto now = Query::Clock::now();
    success &= query.start(now) == Query::Request::awaiting_prompt;
    query.note_prompt(true);
    success &= !query.receive("/cwd/unsolicited");
    success &= query.start(now) == Query::Request::send;
    success &= query.start(now) == Query::Request::pending;
    success &= query.receive("/cwd/first") == "/first";
    success &= query.start(now) == Query::Request::awaiting_prompt;
    query.note_prompt(true);
    success &= query.start(now) == Query::Request::send;
    success &= query.expire(now + std::chrono::seconds(4));
    success &= !query.receive("/cwd/late");
    query.note_prompt(true);
    success &= query.start(now) == Query::Request::send;
    success &= query.receive("/cwd/second") == "/second";

    essh::DirectoryReports reports("essh-session");
    essh::DirectoryReportResult result;
    const std::string ordinary = "\x1b]7;file://ordinary/path\a";
    reports.append(ordinary + "echo\x1b]7;file://essh-session/1/cwd/tmp\aprompt", result);
    success &= result.reports.size() == 1 && result.reports[0].authority == "essh-session"
        && result.reports[0].path == "/1/cwd/tmp" && result.reports[0].visible_offset == ordinary.size() + 4
        && result.visible == ordinary + "echoprompt";
    success &= essh::looks_like_bash_prompt(L"user@linux:~/test folder$ ");
    success &= essh::looks_like_bash_prompt(L"root@linux:/tmp#");
    success &= !essh::looks_like_bash_prompt(L"user@linux:~$ sleep 5");
    success &= !essh::looks_like_bash_prompt(L"[sudo] password for user:");
    success &= check_echo_tail("reported delayed echo split over reads",
                              {"ed\"\\", "n')\r", "\nuser@linux:~$ "}, "user@linux:~$ ");
    success &= check_echo_tail("Readline truncation and VT padding",
                              {"\x1b", "[3;1H<thority\" \"$encoded\"\\n')    \r\n", "user@linux:~$ "},
                              "user@linux:~$ ");
    success &= check_echo_tail("preserve an ordinary prompt and following output",
                              {"\x1b[32muser@linux:~$ ", "ed\"\\n')\r\n"},
                              "\x1b[32muser@linux:~$ ed\"\\n')\r\n");
    success &= check_echo_tail("preserve unrelated line resembling an echo",
                              {"ed\"\\n' but ordinary output\r\n"}, "ed\"\\n' but ordinary output\r\n");
    success &= check_echo_tail("preserve incomplete candidate at shutdown", {"ed\"\\"}, "ed\"\\");
    if (!success) {
        std::cerr << "Directory report or query lifecycle did not match expectations\n";
    }
    return success ? 0 : 1;
}
