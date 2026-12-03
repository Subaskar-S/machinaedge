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
    test_build_info.cpp)
target_link_libraries(machinaedge_core_tests PRIVATE machinaedge_core GTest::gtest_main)
machinaedge_configure_target(machinaedge_core_tests)
gtest_discover_tests(machinaedge_core_tests)
