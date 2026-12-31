#pragma once

#include <atomic>
#include <cstddef>
#include <type_traits>
#include <vector>

namespace chronobook {

template <typename T, std::size_t Capacity>
class SPSCQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "SPSCQueue Capacity must be a power of 2 and at least 2");
    static_assert(std::is_trivially_copyable_v<T>,
                  "SPSCQueue requires trivially copyable types");

public:
    SPSCQueue() : buffer_(Capacity) {}

    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;
    SPSCQueue(SPSCQueue&&) = delete;
    SPSCQueue& operator=(SPSCQueue&&) = delete;

    // Called ONLY by the Producer thread
    bool try_push(const T& item) noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        if (w - cached_read_idx_ == Capacity) {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if (w - cached_read_idx_ == Capacity) {
                return false;
            }
        }

        buffer_[w & kMask] = item;
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    // Called ONLY by the Consumer thread
    bool try_pop(T& out) noexcept {
        const std::size_t r = read_idx_.load(std::memory_order_relaxed);
        if (r == cached_write_idx_) {
            cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
            if (r == cached_write_idx_) {
                return false;
            }
        }

        out = buffer_[r & kMask];
        read_idx_.store(r + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool empty() const noexcept {
        const std::size_t r = read_idx_.load(std::memory_order_acquire);
        const std::size_t w = write_idx_.load(std::memory_order_acquire);
        return r == w;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        const std::size_t r = read_idx_.load(std::memory_order_acquire);
        const std::size_t w = write_idx_.load(std::memory_order_acquire);
        return w - r;
    }

    [[nodiscard]] constexpr std::size_t capacity() const noexcept {
        return Capacity;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    // Producer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> write_idx_{0};
    std::size_t cached_read_idx_{0};

    // Consumer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> read_idx_{0};
    std::size_t cached_write_idx_{0};

    // Ring storage on its own cache line
    alignas(kCacheLineSize) std::vector<T> buffer_;
};

}  // namespace chronobook