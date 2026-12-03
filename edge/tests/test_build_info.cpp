#include "machinaedge/build_info.hpp"

#include <gtest/gtest.h>

#include <regex>
#include <string>

namespace {

TEST(BuildInfo, VersionIsSemanticVersion) {
    const std::regex semver(R"(^\d+\.\d+\.\d+$)");
    EXPECT_TRUE(std::regex_match(std::string(machinaedge::version()), semver));
}

}  // namespace
