#pragma once

#include "types.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace chronobook {

// Contiguous sorted vector of PriceLevel structs with the BEST price at back().
//   IsBid == true  -> ascending prices  (highest / best bid at back())
//   IsBid == false -> descending prices (lowest  / best ask at back())
template <typename Level, bool IsBid>
class FlatPriceBook {
public:
    explicit FlatPriceBook(std::size_t initial_capacity = 256) {
        levels_.reserve(initial_capacity);
    }

    [[nodiscard]] bool empty() const noexcept { return levels_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return levels_.size(); }

    void clear() noexcept { levels_.clear(); }

    [[nodiscard]] std::optional<Price> best_price() const noexcept {
        if (levels_.empty()) {
            return std::nullopt;
        }
        return levels_.back().price;
    }

    [[nodiscard]] Level& best_level() noexcept { return levels_.back(); }
    [[nodiscard]] const Level& best_level() const noexcept { return levels_.back(); }

    // O(1) removal of the emptied best price level during matching.
    void pop_best() noexcept { levels_.pop_back(); }

    // Looks up an existing price level; returns nullptr if absent.
    [[nodiscard]] Level* find(Price price) noexcept {
        if (levels_.empty()) {
            return nullptr;
        }
        if (levels_.back().price == price) {
            return &levels_.back();
        }
        if (comes_before(levels_.back().price, price)) {
            return nullptr;  // Strictly better than current best -> cannot exist
        }

        auto it = std::lower_bound(
            levels_.begin(), levels_.end() - 1, price,
            [](const Level& lvl, Price p) noexcept { return comes_before(lvl.price, p); });

        if (it != levels_.end() - 1 && it->price == price) {
            return &(*it);
        }
        return nullptr;
    }

    [[nodiscard]] const Level* find(Price price) const noexcept {
        if (levels_.empty()) {
            return nullptr;
        }
        if (levels_.back().price == price) {
            return &levels_.back();
        }
        if (comes_before(levels_.back().price, price)) {
            return nullptr;
        }

        auto it = std::lower_bound(
            levels_.begin(), levels_.end() - 1, price,
            [](const Level& lvl, Price p) noexcept { return comes_before(lvl.price, p); });

        if (it != levels_.end() - 1 && it->price == price) {
            return &(*it);
        }
        return nullptr;
    }

    // Returns existing level at `price`, or inserts a new empty level in sorted position.
    Level& get_or_create(Price price) {
        if (levels_.empty() || comes_before(levels_.back().price, price)) {
            Level& lvl = levels_.emplace_back();
            lvl.price = price;
            return lvl;
        }
        if (levels_.back().price == price) {
            return levels_.back();
        }

        auto it = std::lower_bound(
            levels_.begin(), levels_.end() - 1, price,
            [](const Level& lvl, Price p) noexcept { return comes_before(lvl.price, p); });

        if (it != levels_.end() - 1 && it->price == price) {
            return *it;
        }

        it = levels_.emplace(it);
        it->price = price;
        return *it;
    }

    // Erases a level using its pointer directly (avoids a second binary search).
    void erase_level(const Level* level) noexcept {
        const std::ptrdiff_t idx = level - levels_.data();
        if (idx == static_cast<std::ptrdiff_t>(levels_.size()) - 1) {
            levels_.pop_back();
        } else {
            levels_.erase(levels_.begin() + idx);
        }
    }

    // Reverse iterators walk from BEST price -> WORST price (used for FOK & depth snapshots).
    [[nodiscard]] auto rbegin() const noexcept { return levels_.rbegin(); }
    [[nodiscard]] auto rend() const noexcept { return levels_.rend(); }
    [[nodiscard]] const std::vector<Level>& levels() const noexcept { return levels_; }

private:
    // True if price `a` belongs earlier (closer to index 0 / worse) than price `b`.
    static constexpr bool comes_before(Price a, Price b) noexcept {
        if constexpr (IsBid) {
            return a < b;
        } else {
            return a > b;
        }
    }

    std::vector<Level> levels_;
};

}  // namespace chronobook