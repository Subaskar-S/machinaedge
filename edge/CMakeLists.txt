add_library(machinaedge_core STATIC
    src/build_info.cpp)
target_include_directories(machinaedge_core PUBLIC include)
target_compile_features(machinaedge_core PUBLIC cxx_std_20)
target_compile_definitions(machinaedge_core PRIVATE MACHINAEDGE_VERSION="${PROJECT_VERSION}")
machinaedge_configure_target(machinaedge_core)

add_executable(machinaedge_gateway src/main.cpp)
target_link_libraries(machinaedge_gateway PRIVATE machinaedge_core)
machinaedge_configure_target(machinaedge_gateway)

if(MACHINAEDGE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
