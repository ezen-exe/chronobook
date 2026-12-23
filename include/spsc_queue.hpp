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
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        const std::size_t r = read_idx_.load(std::memory_order_acquire);

        if (w - r == Capacity) {
            return false;  // Queue is full
        }

        buffer_[w & kMask] = item;
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    // Called ONLY by the Consumer thread
    [[nodiscard]] bool try_pop(T& out) noexcept {
        const std::size_t r = read_idx_.load(std::memory_order_relaxed);
        const std::size_t w = write_idx_.load(std::memory_order_acquire);

        if (r == w) {
            return false;  // Queue is empty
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

    alignas(64) std::atomic<std::size_t> write_idx_{0};
    alignas(64) std::atomic<std::size_t> read_idx_{0};
    alignas(64) std::vector<T> buffer_;
};

}  // namespace chronobook