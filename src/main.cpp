#include "essh_license.hpp"
#include "essh_version.hpp"
#include "platform/windows/process.hpp"
#include "platform/windows/terminal.hpp"
#include "ssh_mode.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>

int wmain(int argc, wchar_t* argv[])
{
    try {
        if (argc == 2 && std::wstring_view(argv[1]) == L"--version") {
            std::cout << "ESSH " << essh_version << '\n';
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::wstring_view(argv[1]) == L"--license") {
            std::cout << essh_mit_license;
            return EXIT_SUCCESS;
        }
        if (argc == 2 && argv[1] == essh::platform::windows::console_mode_probe_argument) {
            return essh::platform::windows::run_console_mode_probe();
        }
        if (const auto shell = essh::parse_ssh_shell({argv + 1, static_cast<std::size_t>(argc - 1)})) {
            return static_cast<int>(essh::platform::windows::run_interactive_ssh(*shell));
        }
        return static_cast<int>(essh::platform::windows::run_system_ssh());
    } catch (const std::exception& error) {
        std::cerr << "essh: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
