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
    test_anomaly_detector.cpp
    test_backoff.cpp
    test_build_info.cpp
    test_diagnosis.cpp
    test_id_generator.cpp
    test_libmodbus_transport.cpp
    test_machine_config.cpp
    test_machine_worker.cpp
    test_messages.cpp
    test_outbox_dispatcher.cpp
    test_poller.cpp
    test_register_codec.cpp
    test_latency_window.cpp
    test_rolling_stats.cpp
    test_source_guards.cpp
    test_status_message.cpp
    test_storage.cpp
    test_storage_behaviour.cpp
    test_text_checks.cpp
    test_time_format.cpp)
target_link_libraries(machinaedge_core_tests PRIVATE machinaedge_core GTest::gtest_main machinaedge_sqlite)
target_include_directories(machinaedge_core_tests PRIVATE ${PROJECT_SOURCE_DIR}/edge/src)
# Tests read shared contract files (examples, golden vectors, shipped configs) from the repository.
target_compile_definitions(machinaedge_core_tests PRIVATE
    MACHINAEDGE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    MACHINAEDGE_CONTRACT_OUTPUT_DIR="${PROJECT_BINARY_DIR}/contract-output")
machinaedge_configure_target(machinaedge_core_tests)
gtest_discover_tests(machinaedge_core_tests)
