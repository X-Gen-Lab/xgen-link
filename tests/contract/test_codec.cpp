/**
 * \file            test_codec.cpp
 * \brief           Qualified Canonical extensions from an owning C++ caller
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <xlink/codec/canonical.h>

namespace {

TEST(CanonicalConsumer, RejectedExtensionPreservesThePreviousPayloadBorrow) {
    /* The M1 sample4 vector carries a two-byte optional extension. The
     * endpoint interoperability oracle independently supplied both CRCs. */
    const std::array<std::uint8_t, 55> optional = {
        0x01, 0xa1, 0x00, 0x01, 0x2a, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
        0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x7f, 0x02, 0xd5, 0x5d, 0x85,
        0xff, 0x2d, 0x00, 0xe3, 0x33, 0xd5, 0xfd, 0x6a, 0x17, 0x0b, 0x3c};
    xlink_canonical_record_t record{};
    ASSERT_EQ(XLINK_OK, xlink_canonical_decode(optional.data(), optional.size(),
                                               &record));
    ASSERT_EQ(4u, record.payload_size);
    ASSERT_EQ(optional.data() + 43, record.payload);
    EXPECT_EQ(UINT32_C(0x01020304), record.identity.sequence);

    /* The second envelope has a mandatory extension and two valid CRCs.
     * Rejecting it must preserve the caller's earlier view. */
    auto critical = optional;
    critical[39] = 0xff;
    const std::array<std::uint8_t, 8> checksums = {0x87, 0xa5, 0xd4, 0xc9,
                                                   0x6a, 0x17, 0x0b, 0x3c};
    std::copy(checksums.begin(), checksums.end(), critical.end() - 8);
    EXPECT_EQ(
        XLINK_UNSUPPORTED,
        xlink_canonical_decode(critical.data(), critical.size(), &record));
    ASSERT_EQ(optional.data() + 43, record.payload);
    EXPECT_EQ(4u, record.payload_size);
    EXPECT_EQ(UINT32_C(0x01020304), record.identity.sequence);

    /* Transit preserves even extensions the recipient cannot decode. */
    xlink_canonical_hop_t forward{};
    ASSERT_EQ(XLINK_OK, xlink_canonical_inspect(critical.data(),
                                                critical.size(), &forward));
    ASSERT_EQ(1u, forward.remaining_hops);
    auto forwarded = critical;
    ASSERT_EQ(XLINK_OK, xlink_canonical_forward(forwarded.data(),
                                                forwarded.size(), &forward));
    EXPECT_EQ(0u, forwarded[0]);
    EXPECT_TRUE(std::equal(critical.begin() + 1, critical.end() - 4,
                           forwarded.begin() + 1));
    EXPECT_EQ(
        XLINK_UNSUPPORTED,
        xlink_canonical_decode(forwarded.data(), forwarded.size(), &record));

    std::array<std::uint8_t, 51> normalized{};
    std::size_t written = 0;
    ASSERT_EQ(XLINK_OK, xlink_canonical_encode(&record, normalized.data(),
                                               normalized.size(), &written));
    EXPECT_EQ(normalized.size(), written);
    EXPECT_TRUE(std::equal(record.payload, record.payload + record.payload_size,
                           normalized.data() + 39));
}

TEST(CanonicalConsumer, AckHasItsOwnIdentityAndAReferencedEvent) {
    xlink_canonical_record_t ack{};
    ack.kind = XLINK_CANONICAL_ACK;
    ack.code = XLINK_CANONICAL_RECEIVED;
    ack.source_generation = 9;
    ack.target_generation = 7;
    ack.domain = 1;
    ack.source = 2;
    ack.destination = 1;
    ack.source_endpoint = 5;
    ack.destination_endpoint = 4;
    ack.identity.ack.message_id = UINT64_MAX;
    ack.identity.ack.reference = 0;
    std::array<std::uint8_t, 62> wire{};
    std::size_t written = 0;
    ASSERT_EQ(XLINK_OK,
              xlink_canonical_encode(&ack, wire.data(), wire.size(), &written));
    ASSERT_EQ(wire.size(), written);
    xlink_canonical_record_t decoded{};
    ASSERT_EQ(XLINK_OK, xlink_canonical_decode(wire.data(), written, &decoded));
    EXPECT_EQ(XLINK_CANONICAL_ACK, decoded.kind);
    EXPECT_EQ(XLINK_CANONICAL_RECEIVED, decoded.code);
    EXPECT_EQ(UINT64_MAX, decoded.identity.ack.message_id);
    EXPECT_EQ(0u, decoded.identity.ack.reference);
    EXPECT_EQ(0u, decoded.payload_size);
}

} /* namespace */
