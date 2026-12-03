#include "machinaedge/register_codec.hpp"

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "test_support.hpp"

namespace {

using machinaedge::DataType;
using machinaedge::decode_register_value;
using machinaedge::encode_register_value;
using machinaedge::Order;
using machinaedge::RegisterLayout;

RegisterLayout layout(DataType type, double scale = 1.0, double offset = 0.0,
                      Order word_order = Order::kBig, Order byte_order = Order::kBig) {
    return RegisterLayout{type, byte_order, word_order, scale, offset};
}

std::optional<double> decode(const RegisterLayout& l, std::vector<std::uint16_t> words) {
    return decode_register_value(l, words);
}

TEST(RegisterCodec, DecodesScaledUint16LikeTheSimulatedCompressor) {
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kUint16, 0.1), {652}), 65.2);
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kUint16, 0.01), {210}), 2.1);
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kUint16), {1450}), 1450.0);
}

TEST(RegisterCodec, DecodesFloat32LittleWordOrderLikeTheLegacyPress) {
    // 58.0 = 0x42680000; the legacy device sends the low word first.
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kFloat32, 1.0, 0.0, Order::kLittle), {0, 17000}),
                     58.0);
    // Reading the same words as big word order is the classic mistake and gives a different number.
    EXPECT_NE(*decode(layout(DataType::kFloat32), {0, 17000}), 58.0);
}

TEST(RegisterCodec, SignedTypesUseTwosComplement) {
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kInt16), {0xFFFE}), -2.0);
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kInt32), {0xFFFF, 0xFFFF}), -1.0);
    EXPECT_DOUBLE_EQ(*decode(layout(DataType::kInt16, 0.1, -40.0), {1050}), 65.0);
}

TEST(RegisterCodec, RejectsWrongWordCount) {
    EXPECT_FALSE(decode(layout(DataType::kUint16), {}));
    EXPECT_FALSE(decode(layout(DataType::kUint16), {1, 2}));
    EXPECT_FALSE(decode(layout(DataType::kFloat32), {1}));
    EXPECT_FALSE(decode(layout(DataType::kUint32), {1, 2, 3}));
}

TEST(RegisterCodec, RejectsNonFiniteFloat) {
    const auto nan_bits = std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN());
    const auto inf_bits = std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity());
    for (const std::uint32_t bits : {nan_bits, inf_bits}) {
        const auto high = static_cast<std::uint16_t>(bits >> 16U);
        const auto low = static_cast<std::uint16_t>(bits & 0xFFFFU);
        EXPECT_FALSE(decode(layout(DataType::kFloat32), {high, low}));
    }
}

TEST(RegisterCodec, RejectsResultThatOverflowsToInfinity) {
    EXPECT_FALSE(decode(layout(DataType::kUint32, 1e308), {0xFFFF, 0xFFFF}));
}

TEST(RegisterCodec, EncodeSaturatesIntegersAndRejectsBadInput) {
    EXPECT_EQ(*encode_register_value(layout(DataType::kUint16), 1e9),
              (std::vector<std::uint16_t>{0xFFFF}));
    EXPECT_EQ(*encode_register_value(layout(DataType::kUint16), -5.0),
              (std::vector<std::uint16_t>{0}));
    EXPECT_FALSE(encode_register_value(layout(DataType::kUint16), std::nan("")));
    EXPECT_FALSE(encode_register_value(layout(DataType::kUint16, 0.0), 1.0));
    EXPECT_FALSE(encode_register_value(layout(DataType::kFloat32), 1e300));
}

// The same file is checked by the Python simulator, so both sides agree on the bytes.
TEST(RegisterCodec, GoldenVectorsSharedWithTheSimulator) {
    const auto document = machinaedge::testing::read_json(
        machinaedge::testing::repo_path("contracts/vectors/register-codec.json"));
    ASSERT_TRUE(document.at("vectors").is_array());
    ASSERT_GE(document.at("vectors").size(), 20U);
    for (const auto& vector : document.at("vectors")) {
        const std::string name = vector.at("name").get<std::string>();
        const RegisterLayout l{
            *machinaedge::parse_data_type(vector.at("data_type").get<std::string>()),
            *machinaedge::parse_order(vector.at("byte_order").get<std::string>()),
            *machinaedge::parse_order(vector.at("word_order").get<std::string>()),
            vector.at("scale").get<double>(), vector.at("offset").get<double>()};
        const auto registers = vector.at("registers").get<std::vector<std::uint16_t>>();
        const auto value = vector.at("value").get<double>();

        const auto decoded = decode_register_value(l, registers);
        ASSERT_TRUE(decoded.has_value()) << name;
        EXPECT_NEAR(*decoded, value, std::max(1e-9, std::abs(value) * 1e-6)) << name;

        const auto encoded = encode_register_value(l, value);
        ASSERT_TRUE(encoded.has_value()) << name;
        EXPECT_EQ(*encoded, registers) << name;
    }
}

// Property P1: for random register contents, decode then encode returns the same registers,
// for every data type, byte order and word order.
TEST(RegisterCodec, P1_DecodeThenEncodeRoundTripsRandomRegisters) {
    std::mt19937_64 rng(0x4D414348U);  // fixed seed: deterministic
    const std::array<DataType, 5> types{DataType::kUint16, DataType::kInt16, DataType::kUint32,
                                        DataType::kInt32, DataType::kFloat32};
    const std::array<double, 4> scales{1.0, 0.1, 0.01, 2.0};
    constexpr int kIterations = 20000;
    for (int i = 0; i < kIterations; ++i) {
        const DataType type = types.at(rng() % types.size());
        const Order word_order = (rng() & 1U) != 0U ? Order::kLittle : Order::kBig;
        const Order byte_order = (rng() & 1U) != 0U ? Order::kLittle : Order::kBig;
        // Float registers must be exact only with scale 1; integers tolerate any scale.
        const double scale = type == DataType::kFloat32 ? 1.0 : scales.at(rng() % scales.size());
        const RegisterLayout l = layout(type, scale, 0.0, word_order, byte_order);
        std::vector<std::uint16_t> words(machinaedge::register_count(type));
        for (auto& word : words) {
            word = static_cast<std::uint16_t>(rng());
        }
        const auto value = decode_register_value(l, words);
        if (!value) {
            ASSERT_EQ(type, DataType::kFloat32);  // only NaN or infinity may be refused
            continue;
        }
        const auto encoded = encode_register_value(l, *value);
        ASSERT_TRUE(encoded.has_value());
        ASSERT_EQ(*encoded, words) << "iteration " << i;
    }
}

}  // namespace
