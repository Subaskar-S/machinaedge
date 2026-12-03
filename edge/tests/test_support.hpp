#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#ifndef MACHINAEDGE_SOURCE_DIR
#error "MACHINAEDGE_SOURCE_DIR must be defined by the test build"
#endif

namespace machinaedge::testing {

inline std::filesystem::path repo_path(const std::string& relative) {
    return std::filesystem::path(MACHINAEDGE_SOURCE_DIR) / relative;
}

inline nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return nlohmann::json::parse(stream);
}

}  // namespace machinaedge::testing
