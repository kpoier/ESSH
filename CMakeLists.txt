cmake_minimum_required(VERSION 3.21)

project(ESSH VERSION 0.3.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "ESSH requires Windows.")
endif()

add_executable(essh
    src/main.cpp
    src/ssh_mode.cpp
    src/platform/windows/process.cpp
    src/platform/windows/terminal.cpp
)
target_compile_definitions(essh PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
set_target_properties(essh PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
