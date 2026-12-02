#include "ssh_mode.hpp"

#include <algorithm>
#include <cwctype>
#include <string_view>

namespace essh {
namespace {

bool equals_option(std::wstring_view actual, std::wstring_view lowercase)
{
    return std::ranges::equal(actual, lowercase, [](wchar_t left, wchar_t right) {
        return std::towlower(left) == static_cast<wint_t>(right);
    });
}

bool opts_out_of_shell(std::wstring_view option)
{
    constexpr std::wstring_view delimiters = L"= \t";
    const auto end_key = option.find_first_of(delimiters);
    if (end_key == option.npos) {
        return false;
    }
    const auto start_value = option.find_first_not_of(delimiters, end_key);
    if (start_value == option.npos) {
        return false;
    }

    const auto key = option.substr(0, end_key);
    auto value = option.substr(start_value);
    value = value.substr(0, value.find_last_not_of(L" \t") + 1);
    if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"') {
        value = value.substr(1, value.size() - 2);
    }

    return (equals_option(key, L"requesttty") && equals_option(value, L"no"))
        || (equals_option(key, L"sessiontype") && !equals_option(value, L"default"))
        || (equals_option(key, L"remotecommand") && !equals_option(value, L"none"))
        || ((equals_option(key, L"stdinnull") || equals_option(key, L"forkafterauthentication"))
            && equals_option(value, L"yes"));
}

} // namespace

bool requests_ssh_shell(std::span<wchar_t* const> arguments)
{
    constexpr std::wstring_view standalone_flags = L"46AaCgKkMqtvXxYy";
    constexpr std::wstring_view flags_with_values = L"BbcDEeFIiJLlmoPpRSw";
    bool has_host = false;
    bool parse_options = true;

    // This only chooses the terminal path. OpenSSH still receives the original command line.
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const std::wstring_view argument = arguments[index];
        if (parse_options && argument == L"--") {
            parse_options = false;
            continue;
        }
        if (!parse_options || !argument.starts_with(L'-') || argument.size() == 1) {
            if (has_host || argument.empty()) {
                return false;
            }
            has_host = true;
            continue;
        }

        for (std::size_t position = 1; position < argument.size(); ++position) {
            const wchar_t flag = argument[position];
            if (standalone_flags.find(flag) != standalone_flags.npos) {
                continue;
            }
            if (flags_with_values.find(flag) == flags_with_values.npos) {
                return false;
            }

            std::wstring_view value = argument.substr(position + 1);
            if (value.empty()) {
                if (++index == arguments.size()) {
                    return false;
                }
                value = arguments[index];
            }
            if (flag == L'o' && opts_out_of_shell(value)) {
                return false;
            }
            break;
        }
    }

    return has_host;
}

} // namespace essh
