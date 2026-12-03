#include "machinaedge/poller.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "fake_transport.hpp"
#include "test_support.hpp"

namespace {

using machinaedge::ErrorKind;
using machinaedge::LinkState;
using machinaedge::Metric;
using machinaedge::Poller;
using machinaedge::Quality;
using machinaedge::ReadFunction;
using machinaedge::testing::FakeTransport;
using machinaedge::testing::ManualClock;
using machinaedge::testing::read_json;
using machinaedge::testing::repo_path;
using Json = nlohmann::json;
using namespace std::chrono_literals;

machinaedge::MachineConfig config_from(const std::string& file) {
    auto result = machinaedge::load_machine_config_file(repo_path("config/machines/" + file));
    EXPECT_TRUE(result.ok());
    return *result.config;
}

struct Fixture {
    ManualClock clock;
    FakeTransport* transport{nullptr};  // owned by the poller
    std::unique_ptr<Poller> poller;

    explicit Fixture(machinaedge::MachineConfig config) {
        auto owned = std::make_unique<FakeTransport>();
        transport = owned.get();
        poller = std::make_unique<Poller>(std::move(config), std::move(owned), clock);
    }

    /// Compressor map: temperature 65.2, vibration 2.10, pressure 4.50, speed 1450, current 8.4,
    /// voltage 230.0
    void load_compressor_registers() const {
        const std::vector<std::uint16_t> values{652, 210, 450, 1450, 84, 2300};
        for (std::uint16_t i = 0; i < values.size(); ++i) {
            transport->set_register(ReadFunction::kHoldingRegisters, i, values.at(i));
        }
    }
};

machinaedge::ModbusError error_of(ErrorKind kind, std::string message = "scripted") {
    return {kind, 0, std::move(message)};
}

// ---------------------------------------------------------------- reading and decoding

TEST(Poller, ReadsAndDecodesTheCompressorIntoEngineeringUnits) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    const auto result = fixture.poller->poll_once();
    ASSERT_TRUE(result.ok());
    const auto& sample = result.value();
    EXPECT_EQ(sample.machine_id, "machine-01");
    EXPECT_NEAR(sample.readings.at(Metric::kTemperature).value, 65.2, 1e-9);
    EXPECT_NEAR(sample.readings.at(Metric::kVibration).value, 2.1, 1e-9);
    EXPECT_NEAR(sample.readings.at(Metric::kPressure).value, 4.5, 1e-9);
    EXPECT_NEAR(sample.readings.at(Metric::kMotorSpeed).value, 1450.0, 1e-9);
    EXPECT_NEAR(sample.readings.at(Metric::kCurrent).value, 8.4, 1e-9);
    EXPECT_NEAR(sample.readings.at(Metric::kVoltage).value, 230.0, 1e-9);
    for (const auto& [metric, reading] : sample.readings) {
        EXPECT_EQ(reading.quality, Quality::kGood) << machinaedge::metric_name(metric);
    }
    EXPECT_EQ(sample.timestamp, fixture.clock.now());
}

TEST(Poller, MergesContiguousRegistersIntoOneRequest) {
    Fixture fixture(config_from("machine-01.json"));  // 6 contiguous registers, function code 3
    fixture.load_compressor_registers();
    EXPECT_EQ(fixture.poller->request_count(), 1U);
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    ASSERT_EQ(fixture.transport->calls.size(), 1U);
    EXPECT_EQ(fixture.transport->calls.at(0).address, 0);
    EXPECT_EQ(fixture.transport->calls.at(0).count, 6);
    EXPECT_EQ(fixture.transport->calls.at(0).function, ReadFunction::kHoldingRegisters);
}

TEST(Poller, ConvertsModiconAddressesAndDecodesFloat32WithLittleWordOrder) {
    Fixture fixture(config_from("legacy-press-02.json"));
    // 40001/40003/40005 are PDU 0, 2, 4. 58.0 = 0x42680000 sent low word first: [0x0000, 0x4268].
    const auto put_float = [&](std::uint16_t address, float value) {
        const auto bits = std::bit_cast<std::uint32_t>(value);
        fixture.transport->set_register(ReadFunction::kHoldingRegisters, address,
                                        static_cast<std::uint16_t>(bits & 0xFFFFU));
        fixture.transport->set_register(ReadFunction::kHoldingRegisters,
                                        static_cast<std::uint16_t>(address + 1),
                                        static_cast<std::uint16_t>(bits >> 16U));
    };
    put_float(0, 58.0F);
    put_float(2, 12.0F);
    put_float(4, 1.5F);
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 6, 960);
    const auto result = fixture.poller->poll_once();
    ASSERT_TRUE(result.ok());
    EXPECT_DOUBLE_EQ(result.value().readings.at(Metric::kTemperature).value, 58.0);
    EXPECT_DOUBLE_EQ(result.value().readings.at(Metric::kPressure).value, 12.0);
    EXPECT_DOUBLE_EQ(result.value().readings.at(Metric::kVibration).value, 1.5);
    EXPECT_DOUBLE_EQ(result.value().readings.at(Metric::kMotorSpeed).value, 960.0);
    EXPECT_EQ(fixture.transport->calls.at(0).address, 0);  // not 40001
    EXPECT_EQ(fixture.transport->calls.at(0).count, 7);
}

TEST(Poller, SplitsRequestsAtGapsAndAcrossFunctionCodes) {
    auto config = config_from("machine-01.json");
    config.registers.at(3).pdu_address = 20;   // motor_speed moves away from the others
    config.registers.at(4).function_code = 4;  // current becomes an input register
    config.registers.at(4).pdu_address = 4;
    Fixture fixture(std::move(config));
    // Holding: [0..2] temperature, vibration, pressure; [5] voltage; [20] motor speed. Input: [4]
    // current.
    EXPECT_EQ(fixture.poller->request_count(), 4U);
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    ASSERT_EQ(fixture.transport->calls.size(), 4U);
    EXPECT_EQ(fixture.transport->calls.at(0).count, 3);
    EXPECT_EQ(fixture.transport->calls.at(1).address, 5);
    EXPECT_EQ(fixture.transport->calls.at(2).address, 20);
    EXPECT_EQ(fixture.transport->calls.at(3).function, ReadFunction::kInputRegisters);
    EXPECT_EQ(fixture.transport->calls.at(3).address, 4);
}

// ---------------------------------------------------------------- request planning

using machinaedge::plan_reads;
using machinaedge::PlannedRead;
using machinaedge::RegisterExtent;

constexpr auto kHolding = ReadFunction::kHoldingRegisters;
constexpr auto kInput = ReadFunction::kInputRegisters;

std::vector<RegisterExtent> chain(std::uint16_t first, std::size_t length, std::uint16_t width = 1,
                                  ReadFunction function = kHolding) {
    std::vector<RegisterExtent> registers;
    for (std::size_t i = 0; i < length; ++i) {
        registers.push_back({function, static_cast<std::uint16_t>(first + (i * width)), width});
    }
    return registers;
}

TEST(PlanReads, TouchingRegistersBecomeOneRead) {
    EXPECT_EQ(plan_reads(chain(0, 6)), (std::vector<PlannedRead>{{kHolding, 0, 6}}));
}

TEST(PlanReads, InputOrderDoesNotMatter) {
    auto registers = chain(10, 4);
    std::reverse(registers.begin(), registers.end());
    EXPECT_EQ(plan_reads(registers), (std::vector<PlannedRead>{{kHolding, 10, 4}}));
}

TEST(PlanReads, GapsAreNotRead) {
    EXPECT_EQ(plan_reads({{kHolding, 0, 1}, {kHolding, 2, 1}}),
              (std::vector<PlannedRead>{{kHolding, 0, 1}, {kHolding, 2, 1}}));
}

TEST(PlanReads, FunctionCodesAreNeverMerged) {
    EXPECT_EQ(plan_reads({{kInput, 1, 1}, {kHolding, 0, 1}, {kHolding, 1, 1}}),
              (std::vector<PlannedRead>{{kHolding, 0, 2}, {kInput, 1, 1}}));
}

TEST(PlanReads, OverlappingRegistersShareOneRead) {
    EXPECT_EQ(plan_reads({{kHolding, 0, 4}, {kHolding, 2, 4}}),
              (std::vector<PlannedRead>{{kHolding, 0, 6}}));
}

TEST(PlanReads, ExactlyTheLimitStaysInOneRead) {
    EXPECT_EQ(plan_reads(chain(0, 125)), (std::vector<PlannedRead>{{kHolding, 0, 125}}));
}

TEST(PlanReads, OneWordOverTheLimitSplitsIntoTwoReads) {
    EXPECT_EQ(plan_reads(chain(0, 126)),
              (std::vector<PlannedRead>{{kHolding, 0, 125}, {kHolding, 125, 1}}));
}

TEST(PlanReads, WideRegistersNeverStraddleTheLimit) {
    // 63 float32 values = 126 words. The 63rd value would end at word 126 and must start a new
    // read.
    const auto plan = plan_reads(chain(0, 63, 2));
    EXPECT_EQ(plan, (std::vector<PlannedRead>{{kHolding, 0, 124}, {kHolding, 124, 2}}));
}

// Property: for random register layouts every planned read is within the protocol limit, reads of
// the same function never overlap, and every register is fully covered by exactly one read.
TEST(PlanReads, P12_ReadsRespectTheLimitAndCoverEveryRegisterOnce) {
    std::mt19937 engine(2026);  // fixed seed: deterministic
    // std::mt19937::result_type is 64-bit on Linux and 32-bit on macOS, so draw through a
    // fixed-width distribution instead of using the engine output directly.
    const auto draw = [&engine](std::uint32_t upper_inclusive) {
        return std::uniform_int_distribution<std::uint32_t>(0, upper_inclusive)(engine);
    };
    for (int iteration = 0; iteration < 3000; ++iteration) {
        std::vector<RegisterExtent> registers;
        std::uint32_t cursor = draw(39);
        const std::uint32_t length = 1 + draw(299);
        for (std::uint32_t i = 0; i < length && cursor < 60000; ++i) {
            const auto width = static_cast<std::uint16_t>(1 + draw(1));
            const auto function = draw(3) == 0 ? kInput : kHolding;
            registers.push_back({function, static_cast<std::uint16_t>(cursor), width});
            cursor += width + (draw(4) == 0 ? 1 + draw(2) : 0);  // occasional gaps
        }
        const auto plan = plan_reads(registers);
        for (const PlannedRead& read : plan) {
            ASSERT_GE(read.count, 1);
            ASSERT_LE(read.count, machinaedge::kMaxRegistersPerRequest);
        }
        for (const RegisterExtent& item : registers) {
            int covering = 0;
            for (const PlannedRead& read : plan) {
                if (read.function == item.function && item.address >= read.start &&
                    item.address + item.width <= read.start + read.count) {
                    ++covering;
                }
            }
            ASSERT_EQ(covering, 1) << "iteration " << iteration;
        }
        for (std::size_t i = 0; i < plan.size(); ++i) {
            for (std::size_t j = i + 1; j < plan.size(); ++j) {
                if (plan.at(i).function == plan.at(j).function) {
                    ASSERT_LE(plan.at(i).start + plan.at(i).count, plan.at(j).start)
                        << "reads overlap";
                }
            }
        }
    }
}

// ---------------------------------------------------------------- quality

TEST(Poller, OutOfRangeValuesAreStoredAsSuspectAndNeverClamped) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 0,
                                    1317);  // 131.7 C, valid range -20..150
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 1,
                                    6000);  // 60 mm/s, valid max 50
    const auto result = fixture.poller->poll_once();
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().readings.at(Metric::kTemperature).quality,
              Quality::kGood);  // inside the range
    EXPECT_DOUBLE_EQ(result.value().readings.at(Metric::kVibration).value, 60.0);  // kept as read
    EXPECT_EQ(result.value().readings.at(Metric::kVibration).quality, Quality::kSuspect);
    EXPECT_EQ(result.value().readings.at(Metric::kPressure).quality, Quality::kGood);
}

TEST(Poller, ValuesExactlyOnTheLimitAreGood) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 1,
                                    5000);  // 50.00 == valid_max
    const auto result = fixture.poller->poll_once();
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().readings.at(Metric::kVibration).quality, Quality::kGood);
}

// ---------------------------------------------------------------- failures

TEST(Poller, FailedReadProducesNoSample) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.transport->fail_next_reads({error_of(ErrorKind::kTimeout)});
    const auto result = fixture.poller->poll_once();
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kTimeout);
    EXPECT_EQ(fixture.poller->status().consecutive_failures, 1);
    EXPECT_FALSE(fixture.poller->status().last_success.has_value());
}

TEST(Poller, ModbusExceptionIsAFailureButKeepsTheConnection) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.transport->fail_next_reads({{ErrorKind::kException, 2, "illegal address"}});
    ASSERT_FALSE(fixture.poller->poll_once().ok());
    EXPECT_TRUE(fixture.transport->connected());
    EXPECT_EQ(fixture.transport->disconnect_calls, 0);
}

TEST(Poller, StreamErrorsDropTheConnectionAndTheNextPollReconnects) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    fixture.transport->fail_next_reads({error_of(ErrorKind::kConnectionLost)});
    ASSERT_FALSE(fixture.poller->poll_once().ok());
    EXPECT_FALSE(fixture.transport->connected());
    EXPECT_TRUE(fixture.poller->poll_once().ok());
    EXPECT_EQ(fixture.transport->connect_calls, 2);
}

TEST(Poller, ConnectFailureIsAFailureAndNoReadIsAttempted) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.transport->fail_next_connects(1, error_of(ErrorKind::kConnectFailed, "refused"));
    const auto result = fixture.poller->poll_once();
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kConnectFailed);
    EXPECT_TRUE(fixture.transport->calls.empty());
}

TEST(Poller, UndecodableFloatGivesNoSampleAndKindInvalidData) {
    Fixture fixture(config_from("legacy-press-02.json"));
    // float32 NaN = 0x7FC00000 in the temperature registers (low word first).
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 0, 0x0000);
    fixture.transport->set_register(ReadFunction::kHoldingRegisters, 1, 0x7FC0);
    const auto result = fixture.poller->poll_once();
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kInvalidData);
    EXPECT_NE(result.error().message.find("temperature"), std::string::npos);
    EXPECT_TRUE(fixture.transport->connected());  // the stream is fine, the data is not
}

TEST(Poller, TransportReturningTheWrongNumberOfWordsIsRejected) {
    class ShortTransport final : public machinaedge::IModbusTransport {
      public:
        [[nodiscard]] std::optional<machinaedge::ModbusError> connect() override {
            connected_ = true;
            return std::nullopt;
        }
        void disconnect() noexcept override {
            connected_ = false;
        }
        [[nodiscard]] bool connected() const noexcept override {
            return connected_;
        }
        [[nodiscard]] machinaedge::RegisterReadResult read_registers(ReadFunction, std::uint16_t,
                                                                     std::uint16_t) override {
            return std::vector<std::uint16_t>{1};
        }

      private:
        bool connected_{false};
    };
    const ManualClock clock;
    Poller poller(config_from("machine-01.json"), std::make_unique<ShortTransport>(), clock);
    const auto result = poller.poll_once();
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, ErrorKind::kProtocol);
}

// ---------------------------------------------------------------- link state and backoff schedule

TEST(Poller, StartsDisconnectedAndBecomesConnectedAfterASuccess) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    EXPECT_EQ(fixture.poller->status().state, LinkState::kDisconnected);
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    EXPECT_EQ(fixture.poller->status().state, LinkState::kConnected);
    EXPECT_EQ(fixture.poller->status().consecutive_failures, 0);
    EXPECT_EQ(fixture.poller->status().last_success, fixture.clock.now());
}

TEST(Poller, DegradesThenDisconnectsAfterMoreThanMaxRetriesFailures) {
    auto config = config_from("machine-01.json");
    config.connection.max_retries = 2;
    Fixture fixture(std::move(config));
    fixture.load_compressor_registers();
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    fixture.transport->fail_next_reads({error_of(ErrorKind::kTimeout),
                                        error_of(ErrorKind::kTimeout),
                                        error_of(ErrorKind::kTimeout)});
    (void)fixture.poller->poll_once();
    EXPECT_EQ(fixture.poller->status().state, LinkState::kDegraded);
    (void)fixture.poller->poll_once();
    EXPECT_EQ(fixture.poller->status().state, LinkState::kDegraded);
    (void)fixture.poller->poll_once();  // third consecutive failure > max_retries (2)
    EXPECT_EQ(fixture.poller->status().state, LinkState::kDisconnected);
    EXPECT_EQ(fixture.poller->status().consecutive_failures, 3);
    ASSERT_TRUE(fixture.poller->status().last_error.has_value());
    EXPECT_TRUE(fixture.poller->poll_once().ok());  // recovery
    EXPECT_EQ(fixture.poller->status().state, LinkState::kConnected);
    EXPECT_EQ(fixture.poller->status().consecutive_failures, 0);
    EXPECT_FALSE(fixture.poller->status().last_error.has_value());
}

TEST(Poller, ZeroMaxRetriesDisconnectsOnTheFirstFailure) {
    auto config = config_from("machine-01.json");
    config.connection.max_retries = 0;
    Fixture fixture(std::move(config));
    fixture.transport->fail_next_reads({error_of(ErrorKind::kTimeout)});
    (void)fixture.poller->poll_once();
    EXPECT_EQ(fixture.poller->status().state, LinkState::kDisconnected);
}

TEST(Poller, DelayFollowsPollIntervalWhenHealthyAndExponentialBackoffWhenFailing) {
    auto config = config_from("machine-01.json");
    config.connection.poll_interval = 1000ms;
    config.connection.retry_backoff = 500ms;
    Fixture fixture(std::move(config));
    fixture.load_compressor_registers();
    EXPECT_EQ(fixture.poller->next_delay(), 1000ms);
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    EXPECT_EQ(fixture.poller->next_delay(), 1000ms);

    fixture.transport->fail_next_reads(
        std::deque<machinaedge::ModbusError>(10, error_of(ErrorKind::kTimeout)));
    std::vector<long long> delays;
    for (int i = 0; i < 9; ++i) {
        (void)fixture.poller->poll_once();
        delays.push_back(fixture.poller->next_delay().count());
    }
    // 500, 1000, 2000, 4000, 8000, 16000, then capped at 30000.
    EXPECT_EQ(delays,
              (std::vector<long long>{500, 1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000}));

    fixture.transport->fail_next_reads({});
    ASSERT_TRUE(fixture.poller->poll_once().ok());
    EXPECT_EQ(fixture.poller->next_delay(), 1000ms);  // back to the normal interval
}

// ---------------------------------------------------------------- contract

TEST(Poller, SamplesSerialiseToTheCanonicalMetricNamesAndUnits) {
    Fixture fixture(config_from("machine-01.json"));
    fixture.load_compressor_registers();
    const auto result = fixture.poller->poll_once();
    ASSERT_TRUE(result.ok());
    const Json example =
        read_json(repo_path("contracts/examples/valid/telemetry.full-with-suspect.json"));
    for (const auto& [name, entry] : example.at("metrics").items()) {
        const auto metric = machinaedge::parse_metric(name);
        ASSERT_TRUE(metric.has_value()) << name;
        EXPECT_EQ(machinaedge::canonical_unit(*metric), entry.at("unit").get<std::string>())
            << name;
        EXPECT_TRUE(result.value().readings.contains(*metric)) << name;
    }
}

}  // namespace
