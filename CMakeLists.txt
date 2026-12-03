cmake_minimum_required(VERSION 3.25)

project(MachinaEdge
    VERSION 0.1.0
    DESCRIPTION "Offline-first industrial edge gateway for legacy Modbus machines"
    LANGUAGES CXX)

# One language standard for the whole repository.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MACHINAEDGE_BUILD_TESTS "Build unit tests" ON)
option(MACHINAEDGE_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(MACHINAEDGE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(MACHINAEDGE_SANITIZE)
    # Applied globally so every object (including GoogleTest) is instrumented consistently.
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

include(cmake/MachinaEdgeWarnings.cmake)

if(MACHINAEDGE_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(edge)
