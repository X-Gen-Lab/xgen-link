/**
 * \file            test_contracts.cpp
 * \brief           Public ABI and ordinary endpoint behavior from C++
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <gtest/gtest.h>
#include <vector>
#include <xlink/wire.h>
#include <xlink/xlink.h>

TEST(Wire, PriorityAndEveryHopCarryTheSameEndToEndChecksum) {
    xlink_msg_t m{};
    m.source = 3;
    m.destination = 7;
    m.type = XLINK_DATA;
    m.priority = 7;
    m.hops = 31;
    uint8_t bytes[32]{};
    size_t used = 0;
    ASSERT_EQ(XLINK_OK, xlink_wire_encode(&m, bytes, sizeof(bytes), &used));
    xlink_msg_t rx{};
    for (uint8_t hops : {1, 8, 31, 255}) {
        bytes[2] = hops;
        ASSERT_EQ(XLINK_OK, xlink_wire_decode(bytes, used, &rx));
        EXPECT_EQ(rx.hops, hops);
    }
    bytes[1] ^= 1;
    EXPECT_NE(XLINK_OK, xlink_wire_decode(bytes, used, &rx));
}

TEST(Runtime, IndependentOwnersAndExactWorkspaceAdmission) {
    xlink_queue_class_t queues[] = {{64, 1}};
    xlink_runtime_config_t c{};
    c.queues = queues;
    c.queue_class_count = 1;
    c.node_capacity = 1;
    size_t bytes = 0, alignment = 0;
    ASSERT_EQ(XLINK_OK, xlink_runtime_requirements(&c, &bytes, &alignment));
    std::vector<uint8_t> first(bytes), second(bytes);
    xlink_runtime_t *a = nullptr, *b = nullptr;
    EXPECT_NE(XLINK_OK, xlink_runtime_init(&c, first.data(), bytes - 1, &a));
    EXPECT_EQ(nullptr, a);
    ASSERT_EQ(XLINK_OK, xlink_runtime_init(&c, first.data(), bytes, &a));
    ASSERT_EQ(XLINK_OK, xlink_runtime_init(&c, second.data(), bytes, &b));
    EXPECT_NE(a, b);
    ASSERT_EQ(XLINK_OK, xlink_runtime_destroy(a));
    xlink_runtime_stats_t state{};
    EXPECT_EQ(XLINK_OK, xlink_runtime_stats(b, &state));
    EXPECT_EQ(0, state.queued);
    EXPECT_EQ(XLINK_OK, xlink_runtime_destroy(b));
}
