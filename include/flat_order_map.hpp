#pragma once

#include "types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace chronobook {

// Fixed-capacity, zero-allocation open-addressing hash map (OrderId -> Order*)
// using linear probing and backward-shift deletion (no tombstones).
class FlatOrderMap {
public:
    struct Slot {
        OrderId key{0};
        Order* value{nullptr};  // nullptr marks an empty slot
    };

    static_assert(sizeof(Slot) == 16, "Slot must be 16 bytes (4 slots per 64B cache line).");

    explicit FlatOrderMap(std::size_t max_entries = 100'000)
        : capacity_(compute_capacity(max_entries)),
          mask_(capacity_ - 1),
          shift_(compute_shift(capacity_)),
          slots_(capacity_) {}

    // Inserts (key -> value). Returns false if key already exists, value is null, or map is full.
    bool insert(OrderId key, Order* value) noexcept {
        if (value == nullptr || size_ + 1 >= capacity_) {
            return false;
        }

        std::size_t idx = bucket_index(key);
        while (slots_[idx].value != nullptr) {
            if (slots_[idx].key == key) {
                return false;
            }
            idx = (idx + 1) & mask_;
        }

        slots_[idx] = Slot{key, value};
        ++size_;
        return true;
    }

    // Returns Order* if found, or nullptr if not present.
    [[nodiscard]] Order* find(OrderId key) const noexcept {
        std::size_t idx = bucket_index(key);
        while (slots_[idx].value != nullptr) {
            if (slots_[idx].key == key) {
                return slots_[idx].value;
            }
            idx = (idx + 1) & mask_;
        }
        return nullptr;
    }

    [[nodiscard]] bool contains(OrderId key) const noexcept {
        return find(key) != nullptr;
    }

    // Removes key and pulls displaced neighbors backward to preserve probe chains.
    bool erase(OrderId key) noexcept {
        std::size_t idx = bucket_index(key);
        while (slots_[idx].value != nullptr) {
            if (slots_[idx].key == key) {
                std::size_t hole = idx;
                std::size_t curr = (hole + 1) & mask_;

                while (slots_[curr].value != nullptr) {
                    const std::size_t home = bucket_index(slots_[curr].key);
                    if (((hole - home) & mask_) < ((curr - home) & mask_)) {
                        slots_[hole] = slots_[curr];
                        hole = curr;
                    }
                    curr = (curr + 1) & mask_;
                }

                slots_[hole] = Slot{};
                --size_;
                return true;
            }
            idx = (idx + 1) & mask_;
        }
        return false;
    }

    void clear() noexcept {
        std::fill(slots_.begin(), slots_.end(), Slot{});
        size_ = 0;
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    [[nodiscard]] std::size_t bucket_index(OrderId key) const noexcept {
        key ^= key >> 32;
        return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ULL) >> shift_);
    }

    static constexpr std::size_t compute_capacity(std::size_t max_entries) noexcept {
        const std::size_t target = (max_entries < 8) ? 16 : (max_entries * 2);
        std::size_t cap = 16;
        while (cap < target) {
            cap <<= 1;
        }
        return cap;
    }

    static constexpr unsigned int compute_shift(std::size_t capacity) noexcept {
        unsigned int bits = 0;
        while ((std::size_t{1} << bits) < capacity) {
            ++bits;
        }
        return 64U - bits;
    }

    std::size_t capacity_;
    std::size_t mask_;
    unsigned int shift_;
    std::size_t size_{0};
    std::vector<Slot> slots_;
};

}  // namespace chronobook