find_package(nlohmann_json 3.9 CONFIG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBMODBUS REQUIRED IMPORTED_TARGET libmodbus)
pkg_check_modules(LIBMOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
find_package(SQLite3 3.37 REQUIRED)
# CMake 3.28 (Ubuntu 24.04) names the target SQLite::SQLite3, CMake 3.30 and newer SQLite3::SQLite3
# (the old name is deprecated). Use one project-local name that works with both.
if(TARGET SQLite3::SQLite3)
    add_library(machinaedge_sqlite INTERFACE)
    target_link_libraries(machinaedge_sqlite INTERFACE SQLite3::SQLite3)
else()
    add_library(machinaedge_sqlite INTERFACE)
    target_link_libraries(machinaedge_sqlite INTERFACE SQLite::SQLite3)
endif()

add_library(machinaedge_core STATIC
    src/address.cpp
    src/anomaly.cpp
    src/anomaly_detector.cpp
    src/backoff.cpp
    src/build_info.cpp
    src/diagnosis_engine.cpp
    src/gateway.cpp
    src/id_generator.cpp
    src/latency_window.cpp
    src/libmodbus_transport.cpp
    src/logger.cpp
    src/machine_config.cpp
    src/machine_worker.cpp
    src/messages.cpp
    src/metric.cpp
    src/modbus_transport.cpp
    src/mosquitto_sink.cpp
    src/outbox_dispatcher.cpp
    src/poller.cpp
    src/register_codec.cpp
    src/rolling_stats.cpp
    src/sqlite_util.cpp
    src/storage.cpp
    src/status_message.cpp
    src/storage_schema.cpp
    src/text_checks.cpp
    src/time_format.cpp)
target_include_directories(machinaedge_core PUBLIC include)
target_compile_features(machinaedge_core PUBLIC cxx_std_20)
target_compile_definitions(machinaedge_core PRIVATE MACHINAEDGE_VERSION="${PROJECT_VERSION}")
target_include_directories(machinaedge_core PRIVATE src)
target_link_libraries(machinaedge_core PUBLIC nlohmann_json::nlohmann_json PkgConfig::LIBMODBUS PkgConfig::LIBMOSQUITTO machinaedge_sqlite)
machinaedge_configure_target(machinaedge_core)

add_executable(machinaedge_probe src/probe_main.cpp)
target_link_libraries(machinaedge_probe PRIVATE machinaedge_core)
machinaedge_configure_target(machinaedge_probe)

add_executable(machinaedge_gateway src/main.cpp)
target_link_libraries(machinaedge_gateway PRIVATE machinaedge_core)
machinaedge_configure_target(machinaedge_gateway)

if(MACHINAEDGE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
