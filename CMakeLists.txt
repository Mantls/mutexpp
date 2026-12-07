cmake_minimum_required(VERSION 3.25)

project(mutexp
    VERSION 0.1.0
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Generate compile_commands.json (for clangd / IDEs)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "" FORCE)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(MUTEXP_BUILD_TESTS "Build unit tests" ON)

# ---- Dependencies ----
include(FetchContent)

FetchContent_Declare(
    fmt
    URL https://github.com/fmtlib/fmt/archive/refs/tags/12.2.1.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(fmt)

find_package(Threads REQUIRED)

# ---- Shared warning flags ----
add_library(mutexp_warnings INTERFACE)
if(MSVC)
    target_compile_options(mutexp_warnings INTERFACE /W4 /permissive-)
else()
    target_compile_options(mutexp_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()

# ---- Core library (everything except main.cpp) ----
add_library(mutexp
    src/mutexp.cpp)
target_include_directories(mutexp PUBLIC src)
target_link_libraries(mutexp
    PUBLIC Threads::Threads fmt::fmt
    PRIVATE mutexp_warnings)

# ---- Executable ----
add_executable(mutexp_app src/main.cpp)
target_link_libraries(mutexp_app PRIVATE mutexp mutexp_warnings)

# ---- Tests ----
if(MUTEXP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Link compile_commands.json into the source root so clangd finds it
# (points at whichever preset was configured last).
if(PROJECT_IS_TOP_LEVEL)
    file(CREATE_LINK
        ${CMAKE_BINARY_DIR}/compile_commands.json
        ${CMAKE_SOURCE_DIR}/compile_commands.json
        SYMBOLIC)
endif()
