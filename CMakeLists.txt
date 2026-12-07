cmake_minimum_required(VERSION 3.21)

project(ESSH VERSION 1.4.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "ESSH requires Windows.")
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS shell/bash/essh.bash)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS LICENSE)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" ESSH_MIT_LICENSE)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/essh_license.hpp" CONTENT [=[
#pragma once
inline constexpr char essh_mit_license[] = R"essh_license(@ESSH_MIT_LICENSE@)essh_license";
]=] @ONLY)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shell/bash/essh.bash" ESSH_BASH_QUERY)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/essh_bash_query.hpp" CONTENT [=[
#pragma once
inline constexpr char essh_bash_query[] = R"essh_query(@ESSH_BASH_QUERY@)essh_query";
]=] @ONLY)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/essh_version.hpp" CONTENT [=[
#pragma once
inline constexpr char essh_version[] = "@PROJECT_VERSION@";
]=] @ONLY)

add_executable(essh
    src/escape_input.cpp
    src/main.cpp
    src/remote_directory.cpp
    src/ssh_mode.cpp
    src/platform/windows/file_picker.cpp
    src/platform/windows/known_folders.cpp
    src/platform/windows/process.cpp
    src/platform/windows/sftp_directory.cpp
    src/platform/windows/terminal.cpp
    src/platform/windows/transfer.cpp
)
target_link_libraries(essh PRIVATE ole32 shell32)
target_compile_definitions(essh PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(essh PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(essh PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME version COMMAND essh --version)
    string(REPLACE "." "[.]" ESSH_VERSION_PATTERN "${PROJECT_VERSION}")
    set_tests_properties(version PROPERTIES PASS_REGULAR_EXPRESSION "^ESSH ${ESSH_VERSION_PATTERN}[\r\n]*$")
    add_test(NAME license COMMAND essh --license)
    set_tests_properties(license PROPERTIES PASS_REGULAR_EXPRESSION "THE SOFTWARE IS PROVIDED")

    add_executable(essh_upload_test tests/upload.cpp src/platform/windows/transfer.cpp src/remote_directory.cpp)
    target_include_directories(essh_upload_test PRIVATE src)
    target_compile_definitions(essh_upload_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_features(essh_upload_test PRIVATE cxx_std_20)
    add_test(NAME upload COMMAND essh_upload_test)

    add_executable(essh_escape_input_test tests/escape_input.cpp src/escape_input.cpp)
    target_include_directories(essh_escape_input_test PRIVATE src)
    target_compile_features(essh_escape_input_test PRIVATE cxx_std_20)
    add_test(NAME escape_input COMMAND essh_escape_input_test)

    add_executable(essh_remote_directory_test tests/remote_directory.cpp src/remote_directory.cpp)
    target_include_directories(essh_remote_directory_test PRIVATE src)
    target_compile_features(essh_remote_directory_test PRIVATE cxx_std_20)
    add_test(NAME remote_directory COMMAND essh_remote_directory_test)
endif()
