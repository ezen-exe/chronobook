#include "order_book.hpp"
#include "spsc_queue.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <random>
#include <thread>
#include <vector>

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "CHECK failed at " << __FILE__ << ':' << __LINE__ << ": "       \
                      << #cond << '\n';                                                  \
            std::exit(1);                                                                \
        }                                                                                \
    } while (false)

namespace {

using namespace chronobook;

void verify_trades(const std::vector<Trade>& trades) {
    for (const auto& t : trades) {
        CHECK(t.quantity > 0);
        CHECK(t.price > 0);
        CHECK(t.maker_order_id != t.taker_order_id);
    }
}

void verify_book_invariants(const OrderBook& book) {
    const auto best_bid = book.best_bid();
    const auto best_ask = book.best_ask();

    if (best_bid.has_value() && best_ask.has_value()) {
        CHECK(*best_bid < *best_ask);
    }

    CHECK(book.bids().empty() == !best_bid.has_value());
    CHECK(book.asks().empty() == !best_ask.has_value());

    std::size_t counted_orders = 0;

    // Verify bids: walking rbegin() -> rend() must visit strictly descending prices (best -> worst)
    std::optional<Price> prev_bid_price;
    for (auto it = book.bids().rbegin(); it != book.bids().rend(); ++it) {
        const PriceLevel& level = *it;
        const Price price = level.price;

        CHECK(!level.empty());
        CHECK(level.head != nullptr);
        CHECK(level.tail != nullptr);
        CHECK(level.head->prev == nullptr);
        CHECK(level.tail->next == nullptr);

        if (!prev_bid_price.has_value()) {
            CHECK(best_bid.has_value() && price == *best_bid);
        } else {
            CHECK(price < *prev_bid_price);
        }
        prev_bid_price = price;

        std::uint64_t sum_volume = 0;
        const Order* prev = nullptr;
        const Order* last = nullptr;
        for (const Order* curr = level.head; curr != nullptr; curr = curr->next) {
            CHECK(curr->prev == prev);
            CHECK(curr->side == Side::Buy);
            CHECK(curr->price == price);
            CHECK(curr->remaining_qty > 0);
            CHECK(book.has_order(curr->id));
            sum_volume += curr->remaining_qty;
            ++counted_orders;
            prev = curr;
            last = curr;
        }
        CHECK(last == level.tail);
        CHECK(sum_volume == level.total_volume);
        CHECK(book.bid_volume_at(price) == level.total_volume);
    }

    // Verify asks: walking rbegin() -> rend() must visit strictly ascending prices (best -> worst)
    std::optional<Price> prev_ask_price;
    for (auto it = book.asks().rbegin(); it != book.asks().rend(); ++it) {
        const PriceLevel& level = *it;
        const Price price = level.price;

        CHECK(!level.empty());
        CHECK(level.head != nullptr);
        CHECK(level.tail != nullptr);
        CHECK(level.head->prev == nullptr);
        CHECK(level.tail->next == nullptr);

        if (!prev_ask_price.has_value()) {
            CHECK(best_ask.has_value() && price == *best_ask);
        } else {
            CHECK(price > *prev_ask_price);
        }
        prev_ask_price = price;

        std::uint64_t sum_volume = 0;
        const Order* prev = nullptr;
        const Order* last = nullptr;
        for (const Order* curr = level.head; curr != nullptr; curr = curr->next) {
            CHECK(curr->prev == prev);
            CHECK(curr->side == Side::Sell);
            CHECK(curr->price == price);
            CHECK(curr->remaining_qty > 0);
            CHECK(book.has_order(curr->id));
            sum_volume += curr->remaining_qty;
            ++counted_orders;
            prev = curr;
            last = curr;
        }
        CHECK(last == level.tail);
        CHECK(sum_volume == level.total_volume);
        CHECK(book.ask_volume_at(price) == level.total_volume);
    }

    CHECK(counted_orders == book.active_order_count());
}

void drain_book(OrderBook& book) {
    std::vector<OrderId> ids;
    ids.reserve(book.active_order_count());

    for (const auto& level : book.bids().levels()) {
        for (const Order* curr = level.head; curr != nullptr; curr = curr->next) {
            ids.push_back(curr->id);
        }
    }
    for (const auto& level : book.asks().levels()) {
        for (const Order* curr = level.head; curr != nullptr; curr = curr->next) {
            ids.push_back(curr->id);
        }
    }

    for (OrderId id : ids) {
        CHECK(book.cancel_order(id));
    }

    CHECK(book.active_order_count() == 0);
    CHECK(book.bids().empty());
    CHECK(book.asks().empty());
    CHECK(!book.best_bid().has_value());
    CHECK(!book.best_ask().has_value());
}

void test_spsc_single_thread() {
    SPSCQueue<std::uint64_t, 1024> q;
    CHECK(q.empty());
    CHECK(q.size() == 0);

    std::uint64_t out = 0;
    CHECK(!q.try_pop(out));

    // Fill to capacity
    for (std::uint64_t i = 0; i < 1024; ++i) {
        CHECK(q.try_push(i));
    }
    CHECK(q.size() == 1024);
    CHECK(!q.try_push(9999));

    // Pop half to test ring wrap-around
    for (std::uint64_t i = 0; i < 512; ++i) {
        CHECK(q.try_pop(out));
        CHECK(out == i);
    }
    CHECK(q.size() == 512);

    // Refill wrapped slots
    for (std::uint64_t i = 1024; i < 1536; ++i) {
        CHECK(q.try_push(i));
    }
    CHECK(q.size() == 1024);
    CHECK(!q.try_push(9999));

    // Drain and verify strict FIFO ordering
    for (std::uint64_t i = 512; i < 1536; ++i) {
        CHECK(q.try_pop(out));
        CHECK(out == i);
    }
    CHECK(q.empty());
    CHECK(q.size() == 0);
}

void test_spsc_multi_thread() {
    constexpr std::uint64_t kCount = 500'000;
    SPSCQueue<std::uint64_t, 4096> q;

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            while (!q.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        std::uint64_t expected = 1;
        std::uint64_t val = 0;
        while (expected <= kCount) {
            if (q.try_pop(val)) {
                CHECK(val == expected);
                ++expected;
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK(q.empty());
}

void test_randomized_order_book_invariants() {
    constexpr std::size_t kMaxOrders = 16'384;
    constexpr std::size_t kOps = 100'000;

    OrderBook book(kMaxOrders);
    std::mt19937_64 rng(20260404ULL);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(95, 105);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<Trade> trades;
    trades.reserve(64);

    OrderId next_id = 1;
    Timestamp ts = 1;

    for (std::size_t i = 0; i < kOps; ++i) {
        trades.clear();
        const int op = op_dist(rng);

        if (op < 55) {
            // Limit order
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            (void)book.add_order(next_id++, price_dist(rng), qty_dist(rng), side,
                                 OrderType::Limit, ts++, trades);
            verify_trades(trades);
        } else if (op < 65) {
            // Market order
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            (void)book.add_order(next_id++, 0, qty_dist(rng), side,
                                 OrderType::Market, ts++, trades);
            verify_trades(trades);
        } else if (op < 72) {
            // IOC order
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            (void)book.add_order(next_id++, price_dist(rng), qty_dist(rng), side,
                                 OrderType::IOC, ts++, trades);
            verify_trades(trades);
        } else if (op < 78) {
            // FOK order
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            const Quantity qty = qty_dist(rng);
            const OrderStatus st = book.add_order(next_id++, price_dist(rng), qty, side,
                                                  OrderType::FOK, ts++, trades);
            verify_trades(trades);
            if (st == OrderStatus::Filled) {
                Quantity filled = 0;
                for (const auto& t : trades) {
                    filled += t.quantity;
                }
                CHECK(filled == qty);
            } else {
                CHECK(st == OrderStatus::Cancelled);
                CHECK(trades.empty());
            }
        } else if (op < 90 && next_id > 1) {
            // Cancel a recent order
            const OrderId low = (next_id > 512) ? (next_id - 512) : 1;
            std::uniform_int_distribution<OrderId> id_dist(low, next_id - 1);
            (void)book.cancel_order(id_dist(rng));
        } else if (next_id > 1) {
            // Modify a recent order
            const OrderId low = (next_id > 512) ? (next_id - 512) : 1;
            std::uniform_int_distribution<OrderId> id_dist(low, next_id - 1);
            (void)book.modify_order(id_dist(rng), price_dist(rng), qty_dist(rng), ts++, trades);
            verify_trades(trades);
        }

        if ((i + 1) % 2000 == 0) {
            verify_book_invariants(book);
        }
    }

    verify_book_invariants(book);
    drain_book(book);
    verify_book_invariants(book);
}

void test_zero_pool_leaks() {
    constexpr std::size_t kPoolCapacity = 64;
    OrderBook book(kPoolCapacity);

    std::mt19937_64 rng(987654321ULL);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(98, 102);
    std::uniform_int_distribution<Quantity> qty_dist(1, 20);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<Trade> trades;
    OrderId next_id = 1;
    Timestamp ts = 1;

    // Churn thousands of allocations/deallocations through a tiny 64-slot pool
    for (std::size_t i = 0; i < 10'000; ++i) {
        trades.clear();

        if (book.active_order_count() >= kPoolCapacity - 2) {
            if (!book.bids().empty()) {
                (void)book.cancel_order(book.bids().best_level().head->id);
            } else if (!book.asks().empty()) {
                (void)book.cancel_order(book.asks().best_level().head->id);
            }
            continue;
        }

        const int op = op_dist(rng);
        const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;

        if (op < 65) {
            (void)book.add_order(next_id++, price_dist(rng), qty_dist(rng), side,
                                 OrderType::Limit, ts++, trades);
        } else if (op < 80) {
            (void)book.add_order(next_id++, 0, qty_dist(rng), side,
                                 OrderType::Market, ts++, trades);
        } else if (op < 90 && !book.bids().empty()) {
            (void)book.cancel_order(book.bids().best_level().head->id);
        } else if (!book.asks().empty()) {
            (void)book.modify_order(book.asks().best_level().head->id,
                                    price_dist(rng), qty_dist(rng), ts++, trades);
        }
    }

    verify_book_invariants(book);
    drain_book(book);

    // Every single slot in the 64-order pool must be recoverable (0 leaks)
    for (std::size_t i = 0; i < kPoolCapacity; ++i) {
        trades.clear();
        const OrderStatus st = book.add_order(next_id++, 100, 10, Side::Buy,
                                              OrderType::Limit, ts++, trades);
        CHECK(st == OrderStatus::New);
    }
    CHECK(book.active_order_count() == kPoolCapacity);

    // 65th resting order must be rejected since pool is full
    trades.clear();
    CHECK(book.add_order(next_id++, 100, 10, Side::Buy,
                         OrderType::Limit, ts++, trades) == OrderStatus::Rejected);

    drain_book(book);
    verify_book_invariants(book);
}

}  // namespace

int main() {
    test_spsc_single_thread();
    test_spsc_multi_thread();
    test_randomized_order_book_invariants();
    test_zero_pool_leaks();
    std::cout << "All Day 4 stress & invariant tests passed!\n";
    return 0;
}