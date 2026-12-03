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

std::wstring scp_host(std::wstring_view host)
{
    constexpr std::wstring_view host_characters =
        L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    if (host.starts_with(L'[') && host.ends_with(L']')) {
        host.remove_prefix(1);
        host.remove_suffix(1);
    }
    if (host.find(L':') != host.npos) {
        if (host.find_first_not_of(L"0123456789abcdefABCDEF:.%") == host.npos) {
            return L"[" + std::wstring(host) + L"]";
        }
        return {};
    }
    return !host.empty() && !host.starts_with(L'-') && host.find_first_not_of(host_characters) == host.npos
        ? std::wstring(host) : std::wstring{};
}

void add_transfer_option(SshShell& shell, wchar_t flag, std::wstring_view value)
{
    switch (flag) {
    case L'4': case L'6': case L'A': case L'C':
        shell.transfer_options.push_back({L'-', flag});
        break;
    case L'c': case L'F': case L'i': case L'J': case L'o':
        shell.transfer_options.push_back({L'-', flag});
        shell.transfer_options.emplace_back(value);
        break;
    case L'B': shell.transfer_options.push_back(L"-oBindInterface=" + std::wstring(value)); break;
    case L'b': shell.transfer_options.push_back(L"-oBindAddress=" + std::wstring(value)); break;
    case L'I': shell.transfer_options.push_back(L"-oPKCS11Provider=" + std::wstring(value)); break;
    case L'l': shell.transfer_options.push_back(L"-oUser=" + std::wstring(value)); break;
    case L'm': shell.transfer_options.push_back(L"-oMACs=" + std::wstring(value)); break;
    case L'p': shell.transfer_options.push_back(L"-oPort=" + std::wstring(value)); break;
    case L'K':
        shell.transfer_options.emplace_back(L"-oGSSAPIAuthentication=yes");
        shell.transfer_options.emplace_back(L"-oGSSAPIDelegateCredentials=yes");
        break;
    case L'k': shell.transfer_options.emplace_back(L"-oGSSAPIDelegateCredentials=no"); break;
    }
}

} // namespace

std::optional<SshShell> parse_ssh_shell(std::span<wchar_t* const> arguments)
{
    constexpr std::wstring_view standalone_flags = L"46AaCgKkMqtvXxYy";
    constexpr std::wstring_view flags_with_values = L"BbcDEeFIiJLlmoPpRSw";
    SshShell shell;
    std::wstring_view destination;
    bool parse_options = true;

    // This only chooses the terminal path. OpenSSH still receives the original command line.
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const std::wstring_view argument = arguments[index];
        if (parse_options && argument == L"--") {
            parse_options = false;
            continue;
        }
        if (!parse_options || !argument.starts_with(L'-') || argument.size() == 1) {
            if (!destination.empty() || argument.empty()) {
                return std::nullopt;
            }
            destination = argument;
            continue;
        }

        for (std::size_t position = 1; position < argument.size(); ++position) {
            const wchar_t flag = argument[position];
            if (standalone_flags.find(flag) != standalone_flags.npos) {
                add_transfer_option(shell, flag, {});
                continue;
            }
            if (flags_with_values.find(flag) == flags_with_values.npos) {
                return std::nullopt;
            }

            std::wstring_view value = argument.substr(position + 1);
            if (value.empty()) {
                if (++index == arguments.size()) {
                    return std::nullopt;
                }
                value = arguments[index];
            }
            if (flag == L'o' && opts_out_of_shell(value)) {
                return std::nullopt;
            }
            add_transfer_option(shell, flag, value);
            break;
        }
    }

    if (destination.empty()) {
        return std::nullopt;
    }
    // Only reinterpret plain SSH destinations. The original text still goes directly to ssh.exe.
    if (!destination.starts_with(L"ssh://")) {
        const auto at = destination.rfind(L'@');
        shell.transfer_host = scp_host(destination.substr(at + 1));
        if (at != destination.npos) {
            add_transfer_option(shell, L'l', destination.substr(0, at));
        }
    }
    return shell;
}

} // namespace essh
