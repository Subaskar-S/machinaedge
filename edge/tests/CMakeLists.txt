find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()

include(GoogleTest)

add_executable(machinaedge_core_tests
    test_address.cpp
    test_backoff.cpp
    test_build_info.cpp
    test_libmodbus_transport.cpp
    test_machine_config.cpp
    test_poller.cpp
    test_register_codec.cpp
    test_source_guards.cpp
    test_time_format.cpp)
target_link_libraries(machinaedge_core_tests PRIVATE machinaedge_core GTest::gtest_main)
# Tests read shared contract files (examples, golden vectors, shipped configs) from the repository.
target_compile_definitions(machinaedge_core_tests PRIVATE
    MACHINAEDGE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
machinaedge_configure_target(machinaedge_core_tests)
gtest_discover_tests(machinaedge_core_tests)
