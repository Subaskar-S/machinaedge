#include "machinaedge/libmodbus_transport.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fake_modbus_server.hpp"

namespace {

using machinaedge::ConnectionSettings;
using machinaedge::ErrorKind;
using machinaedge::LibmodbusTransport;
using machinaedge::ReadFunction;
using machinaedge::testing::FakeModbusServer;
using machinaedge::testing::ScriptedReply;
using Kind = ScriptedReply::Kind;
using namespace std::chrono_literals;

class LibmodbusTransportTest : public ::testing::Test {
  protected:
    static void SetUpTestSuite() {
        machinaedge::ignore_sigpipe();
    }

    static ConnectionSettings settings_for(std::uint16_t port,
                                           std::chrono::milliseconds timeout = 400ms) {
        ConnectionSettings settings;
        settings.host = "127.0.0.1";
        settings.port = port;
        settings.unit_id = 1;
        settings.timeout = timeout;
        settings.poll_interval = 1000ms;
        return settings;
    }

    static ScriptedReply registers(std::vector<std::uint16_t> words) {
        return ScriptedReply{Kind::kRegisters, std::move(words), 0};
    }
};

TEST_F(LibmodbusTransportTest, ReadsHoldingRegistersAndSendsTheRightRequest) {
    FakeModbusServer server;
    server.script(registers({652, 210, 450}));
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    EXPECT_TRUE(transport.connected());

    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 7, 3);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value(), (std::vector<std::uint16_t>{652, 210, 450}));

    const auto requests = server.requests();
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests.at(0).unit, 1);
    EXPECT_EQ(requests.at(0).function, 3);
    EXPECT_EQ(requests.at(0).address, 7);
    EXPECT_EQ(requests.at(0).count, 3);
}

TEST_F(LibmodbusTransportTest, InputRegistersUseFunctionCodeFour) {
    FakeModbusServer server;
    server.script(registers({1}));
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    ASSERT_TRUE(transport.read_registers(ReadFunction::kInputRegisters, 0, 1).ok());
    EXPECT_EQ(server.requests().at(0).function, 4);
}

TEST_F(LibmodbusTransportTest, ConnectIsIdempotent) {
    FakeModbusServer server;
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    ASSERT_FALSE(transport.connect().has_value());
    // The server counts a connection when its accept loop runs, which can lag the client slightly.
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (server.connections() < 1 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    std::this_thread::sleep_for(50ms);  // give a (wrong) second connection time to show up
    EXPECT_EQ(server.connections(), 1);
}

TEST_F(LibmodbusTransportTest, ConnectionRefusedIsReportedQuickly) {
    std::uint16_t closed_port = 0;
    {
        const FakeModbusServer temporary;  // take a free port, then release it
        closed_port = temporary.port();
    }
    LibmodbusTransport transport(settings_for(closed_port));
    const auto started = std::chrono::steady_clock::now();
    const auto error = transport.connect();
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(error->kind, ErrorKind::kConnectFailed);
    EXPECT_FALSE(transport.connected());
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1500ms);
}

TEST_F(LibmodbusTransportTest, ReadWithoutConnectionFailsWithoutBlocking) {
    LibmodbusTransport transport(settings_for(1));
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 1);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kConnectionLost);
}

TEST_F(LibmodbusTransportTest,
       SilentMachineTimesOutWithinTheConfiguredTimeoutAndDropsTheConnection) {
    FakeModbusServer server;
    server.script({Kind::kSilent, {}, 0});
    LibmodbusTransport transport(settings_for(server.port(), 300ms));
    ASSERT_FALSE(transport.connect().has_value());
    const auto started = std::chrono::steady_clock::now();
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 2);
    const auto elapsed = std::chrono::steady_clock::now() - started;
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kTimeout);
    EXPECT_GE(elapsed, 250ms);
    EXPECT_LT(elapsed, 1200ms);
    EXPECT_FALSE(transport.connected());  // a timed-out stream may be out of sync
}

TEST_F(LibmodbusTransportTest, ModbusExceptionIsReportedWithItsCodeAndKeepsTheConnection) {
    FakeModbusServer server;
    server.script({Kind::kException, {}, 2});  // Illegal Data Address
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 100, 1);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kException);
    EXPECT_EQ(result.error().exception_code, 2);
    EXPECT_TRUE(transport.connected());  // the stream is still valid after an exception frame
}

TEST_F(LibmodbusTransportTest, TruncatedFrameIsAFailureAndDropsTheConnection) {
    FakeModbusServer server;
    server.script({Kind::kTruncated, {1, 2, 3, 4}, 0});
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 4);
    ASSERT_FALSE(result.ok());
    EXPECT_TRUE(result.error().kind == ErrorKind::kConnectionLost ||
                result.error().kind == ErrorKind::kTimeout)
        << machinaedge::to_string(result.error().kind);
    EXPECT_FALSE(transport.connected());
}

TEST_F(LibmodbusTransportTest, PeerClosingTheConnectionIsConnectionLost) {
    FakeModbusServer server;
    server.script({Kind::kClose, {}, 0});
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 1);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kConnectionLost);
    EXPECT_FALSE(transport.connected());
}

TEST_F(LibmodbusTransportTest, GarbageAndWrongTransactionAreRejectedNotDecoded) {
    for (const Kind kind : {Kind::kGarbage, Kind::kWrongTransaction}) {
        FakeModbusServer server;
        server.script({kind, {9, 9}, 0});
        LibmodbusTransport transport(settings_for(server.port(), 500ms));
        ASSERT_FALSE(transport.connect().has_value());
        const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 2);
        EXPECT_FALSE(result.ok()) << static_cast<int>(kind);
        EXPECT_FALSE(transport.connected()) << static_cast<int>(kind);
    }
}

TEST_F(LibmodbusTransportTest, ReconnectsAfterAFailureAndReadsAgain) {
    FakeModbusServer server;
    server.script({Kind::kClose, {}, 0});
    server.script(registers({42}));
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    ASSERT_FALSE(transport.read_registers(ReadFunction::kHoldingRegisters, 0, 1).ok());
    ASSERT_FALSE(transport.connected());
    ASSERT_FALSE(transport.connect().has_value());
    const auto result = transport.read_registers(ReadFunction::kHoldingRegisters, 0, 1);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().at(0), 42);
    EXPECT_EQ(server.connections(), 2);
}

TEST_F(LibmodbusTransportTest, InvalidRequestsAreRejectedBeforeAnyIo) {
    FakeModbusServer server;
    LibmodbusTransport transport(settings_for(server.port()));
    ASSERT_FALSE(transport.connect().has_value());
    for (const auto& [address, count] :
         {std::pair<std::uint16_t, std::uint16_t>{0, 0}, {0, 126}, {65535, 2}}) {
        const auto result =
            transport.read_registers(ReadFunction::kHoldingRegisters, address, count);
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().kind, ErrorKind::kInvalidRequest);
    }
    EXPECT_TRUE(server.requests().empty());
    EXPECT_TRUE(transport.connected());  // nothing was sent, so nothing is out of sync
}

TEST_F(LibmodbusTransportTest, ResolvesHostNames) {
    FakeModbusServer server;
    ConnectionSettings settings = settings_for(server.port());
    settings.host = "localhost";
    LibmodbusTransport transport(settings);
    EXPECT_FALSE(transport.connect().has_value());
}

}  // namespace
