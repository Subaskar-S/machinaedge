#include "machinaedge/id_generator.hpp"
#include "machinaedge/text_checks.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

TEST(IdGenerator, ProducesLowercaseVersion4Rfc4122Uuids) {
    machinaedge::RandomUuidGenerator generator;
    for (int i = 0; i < 1000; ++i) {
        const std::string id = generator.new_uuid();
        ASSERT_TRUE(machinaedge::is_uuid(id)) << id;
        EXPECT_EQ(id.at(14), '4') << id;  // version nibble
        EXPECT_NE(std::string("89ab").find(id.at(19)), std::string::npos)
            << id;  // variant bits 10xx
    }
}

TEST(IdGenerator, IdsAreUniqueAcrossHundredsOfThousandsOfDraws) {
    machinaedge::RandomUuidGenerator generator;
    std::set<std::string> seen;
    constexpr int kDraws = 200000;
    for (int i = 0; i < kDraws; ++i) {
        ASSERT_TRUE(seen.insert(generator.new_uuid()).second)
            << "duplicate after " << i << " draws";
    }
}

TEST(IdGenerator, TwoGeneratorsDoNotShareASequence) {
    machinaedge::RandomUuidGenerator first;
    machinaedge::RandomUuidGenerator second;
    EXPECT_NE(first.new_uuid(), second.new_uuid());
}

TEST(IdGenerator, IsSafeToUseFromSeveralThreads) {
    machinaedge::RandomUuidGenerator generator;
    constexpr int kThreads = 4;
    constexpr int kPerThread = 20000;
    std::vector<std::vector<std::string>> results(kThreads);
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < kPerThread; ++i) {
                results.at(static_cast<std::size_t>(t)).push_back(generator.new_uuid());
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    std::set<std::string> all;
    for (const auto& batch : results) {
        all.insert(batch.begin(), batch.end());
    }
    EXPECT_EQ(all.size(), static_cast<std::size_t>(kThreads) * kPerThread);
}

}  // namespace
