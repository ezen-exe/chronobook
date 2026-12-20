#include "order_book.hpp"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace chronobook;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_empty_and_resting() {
    OrderBook book(16);
    std::vector<Trade> trades;

    check(!book.best_bid().has_value(), "Empty book should have no best bid");
    check(!book.best_ask().has_value(), "Empty book should have no best ask");
    check(book.active_order_count() == 0, "Empty book should have 0 active orders");
    check(!book.cancel_order(999), "Cancelling unknown order should return false");

    // Non-crossing bids and asks
    check(book.add_order(1, 99 * kPriceScale, 10, Side::Buy, OrderType::Limit, 100, trades) == OrderStatus::New,
          "Resting buy 1 should be New");
    check(book.add_order(2, 100 * kPriceScale, 20, Side::Buy, OrderType::Limit, 200, trades) == OrderStatus::New,
          "Resting buy 2 should be New");
    check(book.add_order(3, 102 * kPriceScale, 15, Side::Sell, OrderType::Limit, 300, trades) == OrderStatus::New,
          "Resting sell 3 should be New");
    check(book.add_order(4, 101 * kPriceScale, 25, Side::Sell, OrderType::Limit, 400, trades) == OrderStatus::New,
          "Resting sell 4 should be New");

    check(trades.empty(), "Non-crossing orders must not generate trades");
    check(book.best_bid() == 100 * kPriceScale, "Best bid should be highest price (100)");
    check(book.best_ask() == 101 * kPriceScale, "Best ask should be lowest price (101)");
    check(book.bid_volume_at(100 * kPriceScale) == 20, "Bid volume at 100 should be 20");
    check(book.ask_volume_at(101 * kPriceScale) == 25, "Ask volume at 101 should be 25");
    check(book.ask_volume_at(999 * kPriceScale) == 0, "Missing price level should report 0 volume");
    check(book.active_order_count() == 4, "Should have 4 active orders");
    check(book.has_order(1) && book.has_order(4), "has_order should find resting IDs");
}

void test_exact_and_partial_fills() {
    OrderBook book(16);
    std::vector<Trade> trades;

    // Rest a sell for 30 @ 105
    book.add_order(10, 105 * kPriceScale, 30, Side::Sell, OrderType::Limit, 100, trades);

    // Incoming buy for 10 @ 106 -> fills at maker price 105, leaves 20 on the ask
    OrderStatus s1 = book.add_order(11, 106 * kPriceScale, 10, Side::Buy, OrderType::Limit, 200, trades);
    check(s1 == OrderStatus::Filled, "Incoming buy of 10 should be completely Filled");
    check(trades.size() == 1, "Should emit 1 trade");
    check(trades[0].maker_order_id == 10 && trades[0].taker_order_id == 11, "Trade IDs mismatch");
    check(trades[0].price == 105 * kPriceScale, "Trade must execute at resting maker price (105)");
    check(trades[0].quantity == 10, "Trade quantity should be 10");
    check(trades[0].taker_side == Side::Buy, "Taker side should be Buy");
    check(trades[0].match_ts == 200, "Match timestamp should equal incoming order timestamp");
    check(book.ask_volume_at(105 * kPriceScale) == 20, "Ask volume should drop to 20");
    check(!book.has_order(11), "Filled taker must not rest on book");
    check(book.has_order(10), "Partially filled maker must stay on book");

    // Incoming buy for 35 @ 105 -> fills remaining 20 of maker #10, rests 15 as bid @ 105
    trades.clear();
    OrderStatus s2 = book.add_order(12, 105 * kPriceScale, 35, Side::Buy, OrderType::Limit, 300, trades);
    check(s2 == OrderStatus::PartiallyFilled, "Order #12 should rest as PartiallyFilled");
    check(trades.size() == 1 && trades[0].quantity == 20, "Should fill remaining 20 shares");
    check(!book.has_order(10), "Filled maker #10 should be removed");
    check(!book.best_ask().has_value(), "Ask side should now be empty");
    check(book.best_bid() == 105 * kPriceScale, "Leftover 15 should rest as best bid @ 105");
    check(book.bid_volume_at(105 * kPriceScale) == 15, "Resting bid volume should be 15");
    check(book.has_order(12), "Order #12 should now be active on the book");
}

void test_fifo_and_multi_level_sweep() {
    OrderBook book(16);
    std::vector<Trade> trades;

    // Two bids at 100 (FIFO: #1 before #2) and one bid at 99 (#3)
    book.add_order(1, 100 * kPriceScale, 10, Side::Buy, OrderType::Limit, 10, trades);
    book.add_order(2, 100 * kPriceScale, 15, Side::Buy, OrderType::Limit, 20, trades);
    book.add_order(3, 99 * kPriceScale, 20, Side::Buy, OrderType::Limit, 30, trades);

    // Incoming sell of 30 @ 99 sweeps #1 (10 @ 100), #2 (15 @ 100), and 5 of #3 (@ 99)
    OrderStatus status = book.add_order(4, 99 * kPriceScale, 30, Side::Sell, OrderType::Limit, 40, trades);
    check(status == OrderStatus::Filled, "Sweeping sell should be completely Filled");
    check(trades.size() == 3, "Sweep should produce 3 trades");

    check(trades[0].maker_order_id == 1 && trades[0].quantity == 10 && trades[0].price == 100 * kPriceScale,
          "First trade must hit oldest order #1 at 100");
    check(trades[1].maker_order_id == 2 && trades[1].quantity == 15 && trades[1].price == 100 * kPriceScale,
          "Second trade must hit #2 at 100");
    check(trades[2].maker_order_id == 3 && trades[2].quantity == 5 && trades[2].price == 99 * kPriceScale,
          "Third trade must hit #3 at 99 for 5 shares");
    check(trades[0].taker_side == Side::Sell && trades[2].taker_side == Side::Sell,
          "All trades from match_sell must record taker_side == Side::Sell");

    check(book.best_bid() == 99 * kPriceScale, "Best bid should now be 99");
    check(book.bid_volume_at(100 * kPriceScale) == 0, "Level 100 should be wiped");
    check(book.bid_volume_at(99 * kPriceScale) == 15, "Order #3 should have 15 shares left");
    check(book.active_order_count() == 1, "Only order #3 should remain");
}

void test_cancel_and_guardrails() {
    OrderBook book(2);  // tiny pool to test capacity exhaustion
    std::vector<Trade> trades;

    // Guardrail: zero qty rejected
    check(book.add_order(1, 100 * kPriceScale, 0, Side::Buy, OrderType::Limit, 10, trades) == OrderStatus::Rejected,
          "Zero-quantity order must be rejected");

    // Add two orders at the same price (fills the 2-slot pool)
    check(book.add_order(1, 100 * kPriceScale, 10, Side::Buy, OrderType::Limit, 10, trades) == OrderStatus::New,
          "Order #1 should rest");
    check(book.add_order(1, 100 * kPriceScale, 10, Side::Buy, OrderType::Limit, 15, trades) == OrderStatus::Rejected,
          "Duplicate active OrderId must be rejected");
    check(book.add_order(2, 100 * kPriceScale, 20, Side::Buy, OrderType::Limit, 20, trades) == OrderStatus::New,
          "Order #2 should rest");

    // Pool is full (capacity 2) -> non-matching order #3 must be rejected
    check(book.add_order(3, 100 * kPriceScale, 5, Side::Buy, OrderType::Limit, 30, trades) == OrderStatus::Rejected,
          "Order exceeding OrderPool capacity must be rejected");

    // Cancel #1 -> frees a slot and drops volume from 30 to 20
    check(book.cancel_order(1), "Cancelling active order #1 should succeed");
    check(!book.cancel_order(1), "Double-cancelling #1 should return false");
    check(!book.has_order(1) && book.active_order_count() == 1, "Active count should drop to 1");
    check(book.bid_volume_at(100 * kPriceScale) == 20, "Volume should drop to 20 after cancel");

    // Cancel #2 -> empties level 100 completely
    check(book.cancel_order(2), "Cancelling last order #2 should succeed");
    check(!book.best_bid().has_value(), "Best bid must disappear when level becomes empty");
    check(book.active_order_count() == 0, "Book should be empty");

    // Freed slots must be reusable
    check(book.add_order(3, 105 * kPriceScale, 5, Side::Sell, OrderType::Limit, 40, trades) == OrderStatus::New,
          "Recycled pool slot should accept new order #3");
}

}  // namespace

int main() {
    test_empty_and_resting();
    test_exact_and_partial_fills();
    test_fifo_and_multi_level_sweep();
    test_cancel_and_guardrails();
    std::cout << "All Day 2 OrderBook tests passed!\n";
    return 0;
}