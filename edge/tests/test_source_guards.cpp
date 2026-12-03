// Safety properties that are easiest to prove by inspecting the source tree.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace {

std::vector<std::filesystem::path> gateway_sources() {
    std::vector<std::filesystem::path> files;
    for (const char* directory : {"edge/src", "edge/include"}) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 machinaedge::testing::repo_path(directory))) {
            if (entry.is_regular_file()) {
                files.push_back(entry.path());
            }
        }
    }
    return files;
}

std::string contents(const std::filesystem::path& path) {
    std::ifstream stream(path);
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

// Requirement 2.6: the gateway never writes to a machine.
TEST(SourceGuards, NoModbusWriteFunctionIsEverReferenced) {
    const std::vector<std::string> forbidden{"modbus_write_", "modbus_mask_write",
                                             "modbus_report_slave_id", "modbus_write_and_read",
                                             "modbus_send_raw_request"};
    const auto files = gateway_sources();
    ASSERT_GE(files.size(), 10U);
    for (const auto& path : files) {
        const std::string text = contents(path);
        for (const auto& name : forbidden) {
            EXPECT_EQ(text.find(name), std::string::npos) << path << " references " << name;
        }
    }
}

// Requirement 2.6: only function codes 3 and 4 can be requested through the transport interface.
TEST(SourceGuards, ReadFunctionOffersExactlyTheTwoReadCodes) {
    const std::string header =
        contents(machinaedge::testing::repo_path("edge/include/machinaedge/modbus_transport.hpp"));
    const auto start = header.find("enum class ReadFunction");
    ASSERT_NE(start, std::string::npos);
    const auto end = header.find("};", start);
    const std::string body = header.substr(start, end - start);
    EXPECT_NE(body.find("kHoldingRegisters = 3"), std::string::npos);
    EXPECT_NE(body.find("kInputRegisters = 4"), std::string::npos);
    EXPECT_EQ(body.find(','), body.rfind(','));  // exactly one comma: two enumerators
}

// Requirements 5.6 and 5A.5: detection and diagnosis need no network and no cloud AI. The modules
// may only depend on config, samples, ids and the standard library, so none of them can reach a
// socket, the broker, a machine or an HTTP client.
TEST(SourceGuards, AnomalyDetectionSourcesReferenceNoNetworkOrCloudCode) {
    const std::vector<std::string> modules{"anomaly", "anomaly_detector", "diagnosis_engine",
                                           "rolling_stats"};
    const std::vector<std::string> forbidden{
        "<sys/socket.h>", "<netinet", "<arpa/", "<netdb.h>", "<curl",   "curl_",    "mosquitto",
        "modbus",         "http",     "gemini", "openai",    "socket(", "connect(", "<thread>"};
    for (const auto& module : modules) {
        for (const std::string& path :
             {"edge/include/machinaedge/" + module + ".hpp", "edge/src/" + module + ".cpp"}) {
            const std::string text = contents(machinaedge::testing::repo_path(path));
            ASSERT_FALSE(text.empty()) << path;
            for (const auto& name : forbidden) {
                EXPECT_EQ(text.find(name), std::string::npos) << path << " references " << name;
            }
        }
    }
}
}  // namespace
