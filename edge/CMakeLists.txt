find_package(nlohmann_json 3.9 CONFIG REQUIRED)

add_library(machinaedge_core STATIC
    src/address.cpp
    src/build_info.cpp
    src/machine_config.cpp
    src/metric.cpp
    src/register_codec.cpp)
target_include_directories(machinaedge_core PUBLIC include)
target_compile_features(machinaedge_core PUBLIC cxx_std_20)
target_compile_definitions(machinaedge_core PRIVATE MACHINAEDGE_VERSION="${PROJECT_VERSION}")
target_link_libraries(machinaedge_core PUBLIC nlohmann_json::nlohmann_json)
machinaedge_configure_target(machinaedge_core)

add_executable(machinaedge_gateway src/main.cpp)
target_link_libraries(machinaedge_gateway PRIVATE machinaedge_core)
machinaedge_configure_target(machinaedge_gateway)

if(MACHINAEDGE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
