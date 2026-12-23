#include "order_book.hpp"
#include "spsc_queue.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

namespace {

using namespace chronobook;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

struct alignas(32) TestPacket {
    std::uint64_t seq{0};
    std::int64_t price{0};
    std::uint32_t qty{0};
    std::uint32_t checksum{0};
    std::uint64_t pad{0};
};
static_assert(sizeof(TestPacket) == 32, "TestPacket should match 32-byte TickMessage size");

void test_spsc_single_threaded() {
    // Verify TickMessage itself satisfies SPSCQueue's trivially copyable requirement
    SPSCQueue<TickMessage, 16> tick_queue;
    TickMessage sample_in{};
    TickMessage sample_out{};
    check(tick_queue.try_push(sample_in), "Should push TickMessage into SPSCQueue");
    check(tick_queue.try_pop(sample_out), "Should pop TickMessage from SPSCQueue");
    check(tick_queue.empty(), "TickMessage queue should be empty after pop");

    // Verify full, empty, FIFO order, and ring-buffer wrap-around
    SPSCQueue<std::uint64_t, 4> q;
    std::uint64_t out = 0;

    check(q.capacity() == 4, "Capacity should be 4");
    check(q.empty() && q.size() == 0, "New queue must be empty");
    check(!q.try_pop(out), "Popping empty queue must return false");

    // Fill all 4 slots
    check(q.try_push(10), "Push 10 should succeed");
    check(q.try_push(20), "Push 20 should succeed");
    check(q.try_push(30), "Push 30 should succeed");
    check(q.try_push(40), "Push 40 should succeed");
    check(q.size() == 4 && !q.empty(), "Queue should report size 4");
    check(!q.try_push(50), "Pushing to full queue must return false");

    // Pop 2, then push 2 more to force index wrap-around past slot 3 -> 0, 1
    check(q.try_pop(out) && out == 10, "First pop should be 10");
    check(q.try_pop(out) && out == 20, "Second pop should be 20");
    check(q.size() == 2, "Size should be 2 after popping two");

    check(q.try_push(50), "Wrapped push 50 should succeed");
    check(q.try_push(60), "Wrapped push 60 should succeed");
    check(!q.try_push(70), "Queue should be full again after wrap");

    check(q.try_pop(out) && out == 30, "Third pop should be 30");
    check(q.try_pop(out) && out == 40, "Fourth pop should be 40");
    check(q.try_pop(out) && out == 50, "Wrapped pop should be 50");
    check(q.try_pop(out) && out == 60, "Wrapped pop should be 60");
    check(q.empty() && q.size() == 0, "Queue should be empty after draining");
    check(!q.try_pop(out), "Popping drained queue must return false");
}

void test_spsc_multithreaded() {
    constexpr std::uint64_t kMessages = 1'000'000;
    SPSCQueue<TestPacket, 65536> queue;

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kMessages; ++i) {
            TestPacket pkt{
                .seq      = i,
                .price    = static_cast<std::int64_t>((100 + (i % 50)) * kPriceScale),
                .qty      = static_cast<std::uint32_t>((i % 100) + 1),
                .checksum = static_cast<std::uint32_t>(i ^ 0xA5A5A5A5U),
                .pad      = 0,
            };
            while (!queue.try_push(pkt)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        TestPacket pkt{};
        for (std::uint64_t expected = 1; expected <= kMessages; ++expected) {
            while (!queue.try_pop(pkt)) {
                std::this_thread::yield();
            }
            check(pkt.seq == expected, "Out-of-order or dropped packet detected");
            check(pkt.price == static_cast<std::int64_t>((100 + (expected % 50)) * kPriceScale),
                  "Corrupted price field (torn read)");
            check(pkt.qty == static_cast<std::uint32_t>((expected % 100) + 1),
                  "Corrupted qty field (torn read)");
            check(pkt.checksum == static_cast<std::uint32_t>(expected ^ 0xA5A5A5A5U),
                  "Corrupted checksum field (torn read)");
        }
    });

    producer.join();
    consumer.join();

    check(queue.empty() && queue.size() == 0, "Queue must be empty after 1M message transfer");
}

void verify_book_invariants(const OrderBook& book) {
    // 1. Book must never be crossed (best_bid < best_ask whenever both exist)
    if (book.best_bid().has_value() && book.best_ask().has_value()) {
        check(*book.best_bid() < *book.best_ask(), "Invariant broken: book is crossed (best_bid >= best_ask)");
    }

    std::size_t total_orders = 0;

    // 2. Verify every Bid PriceLevel's linked list, volume, and order count
    Price prev_bid_price = 0;
    bool has_prev_bid = false;
    for (const auto& [price, level] : book.bids()) {
        check(!level.empty(), "Empty bid PriceLevel left in bids_ map");
        check(level.price == price, "Bid PriceLevel::price mismatch");
        if (has_prev_bid) {
            check(price < prev_bid_price, "Bids must be strictly descending");
        }
        prev_bid_price = price;
        has_prev_bid = true;

        std::uint64_t sum_vol = 0;
        std::size_t count = 0;
        Order* prev = nullptr;
        for (Order* curr = level.head; curr != nullptr; curr = curr->next) {
            check(curr->prev == prev, "Broken prev pointer in bid PriceLevel");
            check(curr->side == Side::Buy, "Non-Buy order found in bids_");
            check(curr->price == price, "Order price does not match bid PriceLevel");
            check(curr->remaining_qty > 0, "Zero-qty order still resting on bids_");
            check(book.has_order(curr->id), "Resting bid missing from order_lookup_");
            sum_vol += curr->remaining_qty;
            ++count;
            prev = curr;
        }
        check(prev == level.tail, "Broken tail pointer in bid PriceLevel");
        check(sum_vol == level.total_volume, "Bid PriceLevel::total_volume drift detected");
        check(count == level.order_count, "Bid PriceLevel::order_count drift detected");
        total_orders += count;
    }

    // 3. Verify every Ask PriceLevel's linked list, volume, and order count
    Price prev_ask_price = 0;
    bool has_prev_ask = false;
    for (const auto& [price, level] : book.asks()) {
        check(!level.empty(), "Empty ask PriceLevel left in asks_ map");
        check(level.price == price, "Ask PriceLevel::price mismatch");
        if (has_prev_ask) {
            check(price > prev_ask_price, "Asks must be strictly ascending");
        }
        prev_ask_price = price;
        has_prev_ask = true;

        std::uint64_t sum_vol = 0;
        std::size_t count = 0;
        Order* prev = nullptr;
        for (Order* curr = level.head; curr != nullptr; curr = curr->next) {
            check(curr->prev == prev, "Broken prev pointer in ask PriceLevel");
            check(curr->side == Side::Sell, "Non-Sell order found in asks_");
            check(curr->price == price, "Order price does not match ask PriceLevel");
            check(curr->remaining_qty > 0, "Zero-qty order still resting on asks_");
            check(book.has_order(curr->id), "Resting ask missing from order_lookup_");
            sum_vol += curr->remaining_qty;
            ++count;
            prev = curr;
        }
        check(prev == level.tail, "Broken tail pointer in ask PriceLevel");
        check(sum_vol == level.total_volume, "Ask PriceLevel::total_volume drift detected");
        check(count == level.order_count, "Ask PriceLevel::order_count drift detected");
        total_orders += count;
    }

    // 4. Lookup table size must match total resting orders across both sides
    check(total_orders == book.active_order_count(),
          "order_lookup_ size does not match total resting orders");
}

void drain_book(OrderBook& book) {
    std::vector<OrderId> remaining_ids;
    remaining_ids.reserve(book.active_order_count());

    for (const auto& [price, level] : book.bids()) {
        (void)price;
        for (Order* curr = level.head; curr != nullptr; curr = curr->next) {
            remaining_ids.push_back(curr->id);
        }
    }
    for (const auto& [price, level] : book.asks()) {
        (void)price;
        for (Order* curr = level.head; curr != nullptr; curr = curr->next) {
            remaining_ids.push_back(curr->id);
        }
    }

    for (OrderId id : remaining_ids) {
        check(book.cancel_order(id), "Draining active order must succeed");
    }
    check(book.active_order_count() == 0, "Book must have 0 active orders after drain");
    check(!book.best_bid().has_value() && !book.best_ask().has_value(),
          "Book must have no best bid/ask after drain");
}

void test_order_book_stress() {
    constexpr std::size_t kOps = 100'000;
    OrderBook book(100'000);
    std::vector<Trade> trades;
    std::vector<OrderId> live_candidates;
    live_candidates.reserve(kOps);

    // Fixed seed so any failure is 100% reproducible
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<std::int64_t> price_dist(95, 105);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    OrderId next_id = 1;
    std::uint64_t total_trades = 0;

    for (std::size_t i = 0; i < kOps; ++i) {
        trades.clear();
        const int op = op_dist(rng);
        const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
        const Price price = price_dist(rng) * kPriceScale;
        const Quantity qty = qty_dist(rng);
        const Timestamp ts = static_cast<Timestamp>(i + 1);

        if (op < 55) {
            // Limit order
            const OrderId id = next_id++;
            OrderStatus status = book.add_order(id, price, qty, side, OrderType::Limit, ts, trades);
            check(status != OrderStatus::Rejected, "Limit order should not be rejected when pool has room");
            if (status == OrderStatus::New || status == OrderStatus::PartiallyFilled) {
                live_candidates.push_back(id);
            }
        } else if (op < 65) {
            // Market order
            (void)book.add_order(next_id++, 0, qty, side, OrderType::Market, ts, trades);
        } else if (op < 75) {
            // IOC order
            (void)book.add_order(next_id++, price, qty, side, OrderType::IOC, ts, trades);
        } else if (op < 83) {
            // FOK order
            OrderStatus status = book.add_order(next_id++, price, qty, side, OrderType::FOK, ts, trades);
            if (status == OrderStatus::Cancelled) {
                check(trades.empty(), "Cancelled FOK must emit zero trades");
            }
        } else if (op < 92 && !live_candidates.empty()) {
            // Cancel random candidate
            std::uniform_int_distribution<std::size_t> idx_dist(0, live_candidates.size() - 1);
            const std::size_t idx = idx_dist(rng);
            const OrderId target = live_candidates[idx];
            (void)book.cancel_order(target);
            live_candidates[idx] = live_candidates.back();
            live_candidates.pop_back();
        } else if (!live_candidates.empty()) {
            // Modify random candidate (mix of price/qty changes)
            std::uniform_int_distribution<std::size_t> idx_dist(0, live_candidates.size() - 1);
            const std::size_t idx = idx_dist(rng);
            const OrderId target = live_candidates[idx];
            OrderStatus status = book.modify_order(target, price, qty, ts, trades);
            if (status == OrderStatus::Rejected || status == OrderStatus::Filled) {
                live_candidates[idx] = live_candidates.back();
                live_candidates.pop_back();
            }
        }

        for (const Trade& t : trades) {
            check(t.quantity > 0, "Trade quantity must be > 0");
            check(t.price > 0, "Trade price must be > 0");
        }
        total_trades += trades.size();

        if ((i + 1) % 2'000 == 0) {
            verify_book_invariants(book);
        }
    }

    verify_book_invariants(book);
    check(total_trades > 0, "Stress test should have generated trades");
    drain_book(book);
    verify_book_invariants(book);
}

void test_zero_pool_leaks() {
    // Tight 64-slot pool: churn 10,000 random orders, drain, then prove all 64 slots are still free
    constexpr std::size_t kCap = 64;
    OrderBook book(kCap);
    std::vector<Trade> trades;

    std::mt19937_64 rng(123);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<std::int64_t> price_dist(98, 102);
    std::uniform_int_distribution<Quantity> qty_dist(1, 20);

    OrderId next_id = 1;
    for (std::size_t i = 0; i < 10'000; ++i) {
        trades.clear();
        const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
        const Price price = price_dist(rng) * kPriceScale;
        const Quantity qty = qty_dist(rng);
        (void)book.add_order(next_id++, price, qty, side, OrderType::Limit, static_cast<Timestamp>(i + 1), trades);

        if (i % 5 == 0 && book.active_order_count() > 32) {
            // Periodically cancel oldest resting order from either side
            if (!book.bids().empty()) {
                (void)book.cancel_order(book.bids().begin()->second.head->id);
            } else if (!book.asks().empty()) {
                (void)book.cancel_order(book.asks().begin()->second.head->id);
            }
        }
    }

    drain_book(book);

    // Every single one of the 64 pool slots must be back on the free list
    for (std::size_t i = 0; i < kCap; ++i) {
        OrderStatus s = book.add_order(next_id++, 50 * kPriceScale, 10, Side::Buy, OrderType::Limit,
                                       static_cast<Timestamp>(20'000 + i), trades);
        check(s == OrderStatus::New, "OrderPool leaked a slot during stress churn");
    }
    check(book.active_order_count() == kCap, "All 64 slots should be reusable");
}

}  // namespace

int main() {
    test_spsc_single_threaded();
    test_spsc_multithreaded();
    test_order_book_stress();
    test_zero_pool_leaks();
    std::cout << "All Day 4 SPSCQueue & Stress tests passed!\n";
    return 0;
}