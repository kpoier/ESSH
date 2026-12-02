#include "platform/windows/process.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>

int main()
{
    try {
        return static_cast<int>(essh::platform::windows::run_system_ssh());
    } catch (const std::exception& error) {
        std::cerr << "essh: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
