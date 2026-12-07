#include "escape_input.hpp"

#include <cstddef>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>

namespace {

bool check(std::string_view name, std::initializer_list<std::string_view> chunks,
           std::string_view expected_output, std::size_t expected_help, bool session_ready = true)
{
    essh::EscapeInput input;
    if (session_ready) {
        input.enable_shortcuts();
    }
    essh::EscapeInputResult result;
    for (const auto chunk : chunks) {
        input.append(chunk, result);
    }

    if (result.forwarded != expected_output
        || result.commands != std::vector(expected_help, essh::LocalCommand::help)) {
        std::cerr << name << ": unexpected forwarded input or help count\n";
        return false;
    }
    return true;
}

essh::LocalLineInput::Result local_keys(essh::LocalLineInput& line, std::wstring_view keys)
{
    auto result = essh::LocalLineInput::Result::unchanged;
    for (const wchar_t character : keys) {
        result = line.append(character);
    }
    return result;
}

} // namespace

int main()
{
    bool success = true;
    success &= check("authentication keeps all input before interactive mode",
                     {"yes\r\n", "~h-password\r", "~h\r", "\r", "~h"},
                     "yes\r\n~h-password\r~h\r\r~h", 0, false);
    success &= check("help as first input at the prompt", {"~", "h"}, "", 1);
    success &= check("help after a regular command", {"printf ok\r", "~h"}, "printf ok\r", 1);
    success &= check("split and repeated help", {"\r~", "h~h"}, "\r", 2);
    success &= check("mid-line tilde", {"\r", "echo ~", "h\r"}, "\recho ~h\r", 0);
    success &= check("native escapes and unknown escape",
                     {"\r~", "?\r~.", "\r~~h\r~", "x"}, "\r~?\r~.\r~~h\r~x", 0);
    success &= check("split bracketed paste with a newline",
                     {"\r\x1b[2", "00~\r~", "h\r\x1b[20", "1~\r~h"},
                     "\r\x1b[200~\r~h\r\x1b[201~\r", 1);
    success &= check("paste cannot enable shortcuts during login", {"\x1b[200~\r\x1b[201~~h"},
                     "\x1b[200~\r\x1b[201~~h", 0, false);
    success &= check("unrelated terminal sequence", {"\r\x1b[", "A\r~h"}, "\r\x1b[A\r", 1);
    success &= check("Win32 keys and releases",
                     {"\x1b[13;28;13;1;0;1_\x1b[13;28;13;0;0;1_", "\x1b[0;0;12", "6;1;0;1_",
                      "\x1b[0;0;126;0;0;1_\x1b[72;35;104;1;0;1_"},
                     "\x1b[13;28;13;1;0;1_\x1b[13;28;13;0;0;1_\x1b[0;0;126;0;0;1_", 1);
    success &= check("Win32 native escape preserved",
                     {"\r\x1b[0;0;126;1;0;1_", "\x1b[0;0;126;0;0;1_\x1b[0;0;63;1;0;1_"},
                     "\r\x1b[0;0;126;1;0;1_\x1b[0;0;126;0;0;1_\x1b[0;0;63;1;0;1_", 0);
    success &= check("focus reports do not change line start", {"\x1b[I\r\x1b[O~h"}, "\x1b[I\r\x1b[O", 1);
    success &= check("cursor reports around the first Enter",
                     {"\x1b[12;", "5R\r\x1b[13;1R~", "h"}, "\x1b[12;5R\r\x1b[13;1R", 1);
    success &= check("Win32 Return without a Unicode character",
                     {"echo ok", "\x1b[13;28;0;1;0;1_", "\x1b[192;41;126;1;16;1_", "\x1b[72;35;104;1;0;1_"},
                     "echo ok\x1b[13;28;0;1;0;1_", 1);
    success &= check("IME composition event before a typed tilde",
                     {"\r\x1b[229;41;0;1;16;1_", "\x1b[231;0;126;1;0;1_", "h"},
                     "\r\x1b[229;41;0;1;16;1_", 1);
    success &= check("navigation still changes line start",
                     {"\r\x1b[A~h", "\r~h"}, "\r\x1b[A~h\r", 1);

    essh::EscapeInput input;
    essh::EscapeInputResult result;
    input.append("\x1b", result);
    success &= result.commands.empty() && result.forwarded.empty() && input.has_partial_key_sequence();
    input.flush_partial_key_sequence(result);
    success &= result.forwarded == "\x1b" && !input.has_partial_key_sequence();
    input.enable_shortcuts();
    input.append("~", result);
    input.append("p~h~p", result);
    input.append("\r\x1b[200~~p\x1b[201~", result);
    success &= result.forwarded == "\x1b\r\x1b[200~~p\x1b[201~";
    success &= result.commands == std::vector{essh::LocalCommand::remote_directory, essh::LocalCommand::help,
                                               essh::LocalCommand::remote_directory};
    result = {};
    input.append("\r~", result);
    input.append("u~\x1b[68;32;100;1;0;1_echo ~u\r\x1b[200~~d\x1b[201~", result);
    success &= result.commands == std::vector{essh::LocalCommand::upload, essh::LocalCommand::download};
    success &= result.forwarded == "\recho ~u\r\x1b[200~~d\x1b[201~";
    result = {};
    input.append("\r~", result);
    input.append("l\r\x1b[200~~l\x1b[201~", result);
    success &= result.commands == std::vector{essh::LocalCommand::local_downloads};
    success &= result.forwarded == "\r\r\x1b[200~~l\x1b[201~";
    result = {};
    input.append("\r~\x1b[67;46;99;1;0;1_", result);
    input.append("\recho ~c\r\x1b[200~~c\x1b[201~", result);
    success &= result.commands == std::vector{essh::LocalCommand::local_shell};
    success &= result.forwarded == "\r\recho ~c\r\x1b[200~~c\x1b[201~";
    success &= check("local modes stay disabled during authentication", {"~l\r", "~c\r"}, "~l\r~c\r", 0, false);

    using LineResult = essh::LocalLineInput::Result;
    essh::LocalLineInput upload_source(true);
    local_keys(upload_source, L"\x1b[200~first.txt\r\nsecond.txt\x1b[201~");
    success &= upload_source.append(L'\r') == LineResult::cancelled;
    essh::LocalLineInput browse_source(true);
    success &= browse_source.append(L'\x0f') == LineResult::browse;
    success &= local_keys(browse_source, L"\x1b[79;24;0;1;8;1_") == LineResult::browse;
    success &= local_keys(browse_source, L"\x1b[79;24;0;0;8;1_") == LineResult::unchanged;
    success &= local_keys(browse_source, L"\x1b[200~\x0f" L"test.txt\x1b[201~") == LineResult::unchanged;
    success &= browse_source.text() == L"test.txt" && browse_source.append(L'\r') == LineResult::submitted;
    success &= browse_source.take_line() == L"test.txt";
    success &= browse_source.append(L'\x0f') == LineResult::unchanged;
    essh::LocalLineInput line;
    local_keys(line, L"\x1b[68;32;100;0;0;1_\x1b[I\x1b[12;50R\x1b[70;33;102;1;0;1_");
    local_keys(line, L"\x1b[70;33;102;0;0;1_\x1b[");
    success &= local_keys(line, L"0;0;28204;1;0;1_ name.txt\x1b[13;28;0;1;0;1_") == LineResult::submitted;
    success &= line.take_line() == L"f\u6e2c name.txt";
    success &= local_keys(line, L"\x1b[13;28;13;0;0;1_\n") == LineResult::unchanged;
    success &= local_keys(line, L"\x1b[200~first file\r\nsecond file\x1b[201~") == LineResult::unchanged;
    success &= line.text() == L"first file" && line.append(L'\r') == LineResult::submitted;
    success &= line.take_line() == L"first file";
    local_keys(line, L"\x1b[0;0;27;1;0;1_\x1b[0;0;91;1;0;1_\x1b[0;0;50;1;0;1_00~");
    local_keys(line, L"nested\rignored\x1b[0;0;27;1;0;1_[201~");
    success &= line.text() == L"nested" && line.append(L'\r') == LineResult::submitted;
    success &= line.take_line() == L"nested";
    local_keys(line, L"ac\x1b[D" L"b\x1b[F");
    line.append(static_cast<wchar_t>(0xd83d));
    line.append(static_cast<wchar_t>(0xde00));
    local_keys(line, L"\b\x1b[36;0;0;1;0;1_\x1b[3~");
    success &= line.text() == L"bc" && line.cursor() == 0;
    success &= local_keys(line, L"\x1b[67;46;0;1;8;1_") == LineResult::cancelled;

    essh::LocalLineInput remote_path;
    local_keys(remote_path, L"fi.txt\x1b[H\x1b[C\x1b[C");
    success &= remote_path.append(L'\t') == LineResult::complete;
    success &= local_keys(remote_path, L"\x1b[9;15;9;1;0;1_") == LineResult::complete;
    success &= local_keys(remote_path, L"\x1b[9;15;0;1;0;1_") == LineResult::complete;
    success &= local_keys(remote_path, L"\x1b[9;15;9;0;0;1_\x1b[9;15;9;1;16;1_\x1b[Z") == LineResult::unchanged;
    success &= local_keys(remote_path, L"\x1b[200~\t\x1b[201~") == LineResult::unchanged;
    success &= remote_path.insert_completion(L"le") && remote_path.text() == L"file.txt" && remote_path.cursor() == 4;

    if (!success) {
        std::cerr << "Unexpected terminal input or local command\n";
    }
    return success ? 0 : 1;
}
