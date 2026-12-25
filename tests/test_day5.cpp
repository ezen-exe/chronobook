#include "matching_engine.hpp"

#include <cstdlib>
#include <iostream>
#include <random>

namespace {

using namespace chronobook;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_pipeline_actions() {
    MatchingEngine engine(64);
    engine.enable_trade_log(16);
    engine.start();

    // 1. Add two resting sells: #1 (10 @ 100), #2 (20 @ 101)
    engine.submit(TickMessage{10, 1, 100 * kPriceScale, 10, OrderAction::Add, Side::Sell, OrderType::Limit, 0});
    engine.submit(TickMessage{20, 2, 101 * kPriceScale, 20, OrderAction::Add, Side::Sell, OrderType::Limit, 0});

    // 2. Crossing buy #3 (15 @ 101) -> fills #1 (10 @ 100) and 5 of #2 (@ 101)
    engine.submit(TickMessage{30, 3, 101 * kPriceScale, 15, OrderAction::Add, Side::Buy, OrderType::Limit, 0});

    // 3. Modify remaining 15 of #2 down to 10 @ 101 (in-place reduction)
    engine.submit(TickMessage{40, 2, 101 * kPriceScale, 10, OrderAction::Modify, Side::Sell, OrderType::Limit, 0});

    // 4. Add resting bid #4 (25 @ 99), then cancel it
    engine.submit(TickMessage{50, 4, 99 * kPriceScale, 25, OrderAction::Add, Side::Buy, OrderType::Limit, 0});
    engine.submit(TickMessage{60, 4, 0, 0, OrderAction::Cancel, Side::Buy, OrderType::Limit, 0});

    // 5. Add resting bid #5 (12 @ 98) so book ends with 1 bid and 1 ask
    engine.submit(TickMessage{70, 5, 98 * kPriceScale, 12, OrderAction::Add, Side::Buy, OrderType::Limit, 0});

    engine.stop();

    check(engine.processed_ticks() == 7, "All 7 submitted ticks must be processed");
    check(engine.total_trades() == 2, "Expected exactly 2 trades");
    check(engine.trade_log().size() == 2, "Trade log should capture both trades");
    check(engine.trade_log()[0].maker_order_id == 1 && engine.trade_log()[0].quantity == 10,
          "First trade should fill maker #1 for 10");
    check(engine.trade_log()[1].maker_order_id == 2 && engine.trade_log()[1].quantity == 5,
          "Second trade should fill maker #2 for 5");

    const OrderBook& book = engine.book();
    check(book.best_ask() == 101 * kPriceScale && book.ask_volume_at(101 * kPriceScale) == 10,
          "Ask #2 should have 10 shares left @ 101 after modify");
    check(book.best_bid() == 98 * kPriceScale && book.bid_volume_at(98 * kPriceScale) == 12,
          "Only bid #5 (12 @ 98) should remain after cancelling #4");
    check(book.active_order_count() == 2, "Exactly 2 active orders should remain");
}

void test_high_volume_drain() {
    constexpr std::uint64_t kTicks = 200'000;
    MatchingEngine engine(250'000);
    engine.start();

    std::mt19937_64 rng(777);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<std::uint64_t> price_dist(95, 105);
    std::uniform_int_distribution<Quantity> qty_dist(1, 30);

    for (std::uint64_t i = 1; i <= kTicks; ++i) {
        TickMessage msg{
            .enqueue_ts = i,
            .order_id   = i,
            .price      = price_dist(rng) * kPriceScale,
            .quantity   = qty_dist(rng),
            .action     = OrderAction::Add,
            .side       = (side_dist(rng) == 0) ? Side::Buy : Side::Sell,
            .type       = OrderType::Limit,
            .reserved   = 0,
        };
        engine.submit(msg);
    }

    // Immediately call stop() right after submitting — must drain every single tick
    engine.stop();

    check(engine.processed_ticks() == kTicks, "Shutdown drain dropped ticks");
    check(engine.total_trades() > 0, "200k random ticks should produce trades");
    if (engine.book().best_bid().has_value() && engine.book().best_ask().has_value()) {
        check(*engine.book().best_bid() < *engine.book().best_ask(),
              "Book must never end up crossed after threaded stream");
    }
}

void test_latency_tracking() {
    constexpr std::size_t kSamples = 1'000;
    MatchingEngine engine(4'096);
    engine.enable_latency_tracking(kSamples);
    engine.start();

    for (std::size_t i = 1; i <= kSamples; ++i) {
        TickMessage msg{
            .enqueue_ts = now_ns(),
            .order_id   = static_cast<OrderId>(i),
            .price      = (100 + (i % 5)) * kPriceScale,
            .quantity   = 10,
            .action     = OrderAction::Add,
            .side       = (i % 2 == 0) ? Side::Buy : Side::Sell,
            .type       = OrderType::Limit,
            .reserved   = 0,
        };
        engine.submit(msg);
    }

    engine.stop();

    check(engine.processed_ticks() == kSamples, "All latency sample ticks must be processed");
    check(engine.latencies_ns().size() == kSamples, "Should record 1 latency sample per tick");
}

}  // namespace

int main() {
    test_pipeline_actions();
    test_high_volume_drain();
    test_latency_tracking();
    std::cout << "All Day 5 MatchingEngine pipeline tests passed!\n";
    return 0;
}