// vtb/thread_safe_queue.hpp - Bounded queue for handing data between threads.
//
// The receive thread pushes frames and the test thread pops them with a
// timeout.
#pragma once

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>

namespace vtb {

template <typename T>
class ThreadSafeQueue {
public:
    explicit ThreadSafeQueue(std::size_t capacity) : capacity_(capacity) { assert(capacity > 0); }

    ThreadSafeQueue(const ThreadSafeQueue&) = delete;
    ThreadSafeQueue& operator=(const ThreadSafeQueue&) = delete;

    /// When full, drops the oldest item. Returns false if something was dropped
    /// or the queue is closed.
    bool push(T item)
    {
        bool ok = true;
        {
            std::lock_guard lock(mutex_);
            if (closed_) {
                return false;
            }
            if (items_.size() >= capacity_) {
                items_.pop_front();
                ++dropped_;
                ok = false;
            }
            items_.push_back(std::move(item));
        }
        cv_.notify_one();
        return ok;
    }

    /// Takes the oldest item, waiting up to `timeout` for one to arrive.
    /// Returns nullopt on timeout, or at once if the queue is closed and empty.
    template <typename Rep, typename Period>
    std::optional<T> pop_for(std::chrono::duration<Rep, Period> timeout)
    {
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, timeout, [this] { return !items_.empty() || closed_; });
        if (items_.empty()) {
            return std::nullopt;
        }
        T item = std::move(items_.front());
        items_.pop_front();
        return item;
    }

    std::optional<T> try_pop() { return pop_for(std::chrono::milliseconds{0}); }

    /// Wakes all waiters and refuses new pushes. Queued items can still be popped.
    void close()
    {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        cv_.notify_all();
    }

    /// Returns how many items were removed.
    std::size_t clear()
    {
        std::lock_guard lock(mutex_);
        const std::size_t n = items_.size();
        items_.clear();
        return n;
    }

    [[nodiscard]] bool is_closed() const
    {
        std::lock_guard lock(mutex_);
        return closed_;
    }

    [[nodiscard]] std::size_t size() const
    {
        std::lock_guard lock(mutex_);
        return items_.size();
    }

    /// Items dropped because the queue was full.
    [[nodiscard]] std::uint64_t dropped() const
    {
        std::lock_guard lock(mutex_);
        return dropped_;
    }

private:
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<T> items_;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;
};

}  // namespace vtb
