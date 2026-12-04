// Unit tests for ThreadSafeQueue. The TSan build checks them for data races.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <numeric>
#include <thread>
#include <vector>

#include "vtb/thread_safe_queue.hpp"

namespace vtb {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

TEST(ThreadSafeQueue, PopsInFifoOrder)
{
    ThreadSafeQueue<int> q(8);
    for (int i = 0; i < 5; ++i) {
        q.push(i);
    }
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(q.try_pop(), i);
    }
    EXPECT_EQ(q.try_pop(), std::nullopt);
}

TEST(ThreadSafeQueue, PopTimesOutWhenEmpty)
{
    ThreadSafeQueue<int> q(8);
    const auto t0 = Clock::now();
    EXPECT_EQ(q.pop_for(50ms), std::nullopt);
    EXPECT_GE(Clock::now() - t0, 50ms);
}

TEST(ThreadSafeQueue, DropsTheOldestItemWhenFull)
{
    ThreadSafeQueue<int> q(3);
    EXPECT_TRUE(q.push(1));
    EXPECT_TRUE(q.push(2));
    EXPECT_TRUE(q.push(3));
    EXPECT_FALSE(q.push(4));
    EXPECT_EQ(q.dropped(), 1u);
    EXPECT_EQ(q.try_pop(), 2);
    EXPECT_EQ(q.try_pop(), 3);
    EXPECT_EQ(q.try_pop(), 4);
}

TEST(ThreadSafeQueue, CloseWakesAWaitingConsumerAtOnce)
{
    ThreadSafeQueue<int> q(8);
    std::thread closer([&] {
        std::this_thread::sleep_for(20ms);
        q.close();
    });
    const auto t0 = Clock::now();
    EXPECT_EQ(q.pop_for(5s), std::nullopt);
    EXPECT_LT(Clock::now() - t0, 2s);
    closer.join();
    EXPECT_FALSE(q.push(1)) << "a closed queue refuses new items";
}

TEST(ThreadSafeQueue, ItemsQueuedBeforeCloseCanStillBePopped)
{
    ThreadSafeQueue<int> q(8);
    q.push(7);
    q.close();
    EXPECT_EQ(q.try_pop(), 7);
    EXPECT_EQ(q.try_pop(), std::nullopt);
}

TEST(ThreadSafeQueue, DeliversEverythingFromManyProducers)
{
    constexpr int kProducers = 4;
    constexpr int kItemsEach = 5000;
    ThreadSafeQueue<int> q(kProducers * kItemsEach);  // big enough that nothing drops

    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&q, p] {
            for (int i = 0; i < kItemsEach; ++i) {
                q.push(p * kItemsEach + i);
            }
        });
    }

    long long sum = 0;
    int count = 0;
    while (count < kProducers * kItemsEach) {
        if (const auto item = q.pop_for(1s)) {
            sum += *item;
            ++count;
        } else {
            FAIL() << "timed out after " << count << " items";
        }
    }
    for (std::thread& t : producers) {
        t.join();
    }
    const long long n = kProducers * kItemsEach;
    EXPECT_EQ(sum, n * (n - 1) / 2);
    EXPECT_EQ(q.dropped(), 0u);
}

}  // namespace
}  // namespace vtb
