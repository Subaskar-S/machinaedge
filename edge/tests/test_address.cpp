#include "machinaedge/address.hpp"

#include <gtest/gtest.h>

namespace {

using machinaedge::AddressConvention;
using machinaedge::to_pdu_address;

TEST(Address, PduAddressIsUsedAsIs) {
    EXPECT_EQ(to_pdu_address(AddressConvention::kPdu, 0), 0);
    EXPECT_EQ(to_pdu_address(AddressConvention::kPdu, 65535), 65535);
}

TEST(Address, PduRejectsOutOfRange) {
    EXPECT_FALSE(to_pdu_address(AddressConvention::kPdu, -1));
    EXPECT_FALSE(to_pdu_address(AddressConvention::kPdu, 65536));
}

TEST(Address, ModiconFiveDigitReferenceStartsAtPduZero) {
    // The classic trap: 40001 in a manual is PDU address 0, not 40001.
    EXPECT_EQ(to_pdu_address(AddressConvention::kModicon4xxxx, 40001), 0);
    EXPECT_EQ(to_pdu_address(AddressConvention::kModicon4xxxx, 40003), 2);
    EXPECT_EQ(to_pdu_address(AddressConvention::kModicon4xxxx, 49999), 9998);
}

TEST(Address, ModiconSixDigitReferenceStartsAtPduZero) {
    EXPECT_EQ(to_pdu_address(AddressConvention::kModicon4xxxx, 400001), 0);
    EXPECT_EQ(to_pdu_address(AddressConvention::kModicon4xxxx, 465536), 65535);
}

TEST(Address, ModiconRejectsEverythingOutsideItsTwoRanges) {
    for (const std::int64_t bad : {-1, 0, 1, 40000, 50000, 99999, 100000, 400000, 465537, 500000}) {
        EXPECT_FALSE(to_pdu_address(AddressConvention::kModicon4xxxx, bad)) << bad;
    }
}

// Property P2: every valid reference converts, and the conversion is a bijection onto its PDU
// range.
TEST(Address, P2_EveryModiconReferenceMapsToExactlyOnePduAddress) {
    for (std::int64_t reference = 40001; reference <= 49999; ++reference) {
        const auto pdu = to_pdu_address(AddressConvention::kModicon4xxxx, reference);
        ASSERT_TRUE(pdu.has_value()) << reference;
        EXPECT_EQ(static_cast<std::int64_t>(*pdu) + 40001, reference);
    }
    for (std::int64_t reference = 400001; reference <= 465536; ++reference) {
        const auto pdu = to_pdu_address(AddressConvention::kModicon4xxxx, reference);
        ASSERT_TRUE(pdu.has_value()) << reference;
        EXPECT_EQ(static_cast<std::int64_t>(*pdu) + 400001, reference);
    }
}

TEST(Address, ParsesConventionNames) {
    EXPECT_EQ(machinaedge::parse_address_convention("pdu"), AddressConvention::kPdu);
    EXPECT_EQ(machinaedge::parse_address_convention("modicon_4xxxx"),
              AddressConvention::kModicon4xxxx);
    EXPECT_FALSE(machinaedge::parse_address_convention("PDU"));
    EXPECT_FALSE(machinaedge::parse_address_convention(""));
}

}  // namespace
