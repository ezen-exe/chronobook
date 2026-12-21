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

void test_market_orders() {
    OrderBook book(16);
    std::vector<Trade> trades;

    // Seed two ask levels: 10 @ 100 and 15 @ 102
    book.add_order(1, 100 * kPriceScale, 10, Side::Sell, OrderType::Limit, 10, trades);
    book.add_order(2, 102 * kPriceScale, 15, Side::Sell, OrderType::Limit, 20, trades);

    // Market buy for 20 (price = 0 should be ignored) -> sweeps 10 @ 100 + 10 @ 102
    OrderStatus s1 = book.add_order(3, 0, 20, Side::Buy, OrderType::Market, 30, trades);
    check(s1 == OrderStatus::Filled, "Market buy with sufficient liquidity should be Filled");
    check(trades.size() == 2, "Market buy should generate 2 trades across levels");
    check(trades[0].price == 100 * kPriceScale && trades[0].quantity == 10, "First fill should be 10 @ 100");
    check(trades[1].price == 102 * kPriceScale && trades[1].quantity == 10, "Second fill should be 10 @ 102");
    check(book.ask_volume_at(102 * kPriceScale) == 5, "5 shares should remain at 102");

    // Market buy for 20 when only 5 exist -> fills 5, cancels leftover 15 (must NOT rest)
    trades.clear();
    OrderStatus s2 = book.add_order(4, 0, 20, Side::Buy, OrderType::Market, 40, trades);
    check(s2 == OrderStatus::Cancelled, "Under-filled Market order should return Cancelled");
    check(trades.size() == 1 && trades[0].quantity == 5, "Market order should still fill available 5 shares");
    check(!book.best_ask().has_value(), "All asks should be consumed");
    check(!book.best_bid().has_value(), "Market leftover must never rest on the book");
    check(book.active_order_count() == 0, "Book should be completely empty");
}

void test_ioc_orders() {
    OrderBook book(16);
    std::vector<Trade> trades;

    book.add_order(1, 100 * kPriceScale, 10, Side::Sell, OrderType::Limit, 10, trades);
    book.add_order(2, 105 * kPriceScale, 20, Side::Sell, OrderType::Limit, 20, trades);

    // IOC buy for 25 @ 102 -> fills 10 @ 100, cancels remaining 15 (105 is too expensive)
    OrderStatus s1 = book.add_order(3, 102 * kPriceScale, 25, Side::Buy, OrderType::IOC, 30, trades);
    check(s1 == OrderStatus::Cancelled, "Partially filled IOC should return Cancelled");
    check(trades.size() == 1 && trades[0].quantity == 10, "IOC should fill 10 @ 100");
    check(!book.best_bid().has_value(), "IOC leftover must not rest as a bid");
    check(book.best_ask() == 105 * kPriceScale, "Ask @ 105 should remain untouched");

    // IOC buy for 20 @ 105 -> fills completely
    trades.clear();
    OrderStatus s2 = book.add_order(4, 105 * kPriceScale, 20, Side::Buy, OrderType::IOC, 40, trades);
    check(s2 == OrderStatus::Filled, "Fully matched IOC should return Filled");
    check(trades.size() == 1 && trades[0].quantity == 20, "IOC should fill all 20 @ 105");
    check(book.active_order_count() == 0, "Book should be empty");
}

void test_fok_orders() {
    OrderBook book(16);
    std::vector<Trade> trades;

    // Seed bids: 10 @ 101, 15 @ 100 (total 25 at >= 100)
    book.add_order(1, 101 * kPriceScale, 10, Side::Buy, OrderType::Limit, 10, trades);
    book.add_order(2, 100 * kPriceScale, 15, Side::Buy, OrderType::Limit, 20, trades);

    // FOK sell for 30 @ 100 -> only 25 available -> killed untouched
    OrderStatus s1 = book.add_order(3, 100 * kPriceScale, 30, Side::Sell, OrderType::FOK, 30, trades);
    check(s1 == OrderStatus::Cancelled, "Unfillable FOK must return Cancelled");
    check(trades.empty(), "Failed FOK must emit zero trades");
    check(book.bid_volume_at(101 * kPriceScale) == 10 && book.bid_volume_at(100 * kPriceScale) == 15,
          "Failed FOK must leave existing book completely untouched");
    check(!book.best_ask().has_value(), "Failed FOK must not rest on book");

    // FOK sell for 25 @ 100 -> exact liquidity exists -> fills 100%
    OrderStatus s2 = book.add_order(4, 100 * kPriceScale, 25, Side::Sell, OrderType::FOK, 40, trades);
    check(s2 == OrderStatus::Filled, "Fillable FOK must return Filled");
    check(trades.size() == 2, "FOK sell should sweep both bid levels");
    check(trades[0].quantity == 10 && trades[1].quantity == 15, "FOK should fill 10 + 15");
    check(book.active_order_count() == 0, "Book should be empty after FOK sweep");
}

void test_modify_order() {
    OrderBook book(16);
    std::vector<Trade> trades;

    // Guardrails: unknown ID & zero qty
    check(book.modify_order(999, 100 * kPriceScale, 10, 10, trades) == OrderStatus::Rejected,
          "Modifying unknown order must be Rejected");

    // Two resting bids at 100: #1 (20) ahead of #2 (15)
    book.add_order(1, 100 * kPriceScale, 20, Side::Buy, OrderType::Limit, 10, trades);
    book.add_order(2, 100 * kPriceScale, 15, Side::Buy, OrderType::Limit, 20, trades);

    check(book.modify_order(1, 100 * kPriceScale, 0, 25, trades) == OrderStatus::Rejected,
          "Modifying to zero qty must be Rejected");

    // 1. Fast path: reduce #1 from 20 -> 10 at same price (MUST keep FIFO priority ahead of #2)
    OrderStatus m1 = book.modify_order(1, 100 * kPriceScale, 10, 30, trades);
    check(m1 == OrderStatus::New, "In-place qty reduction should preserve status");
    check(book.bid_volume_at(100 * kPriceScale) == 25, "Level volume should drop from 35 to 25");

    // Verify #1 is still ahead of #2 by selling 10 @ 100
    book.add_order(10, 100 * kPriceScale, 10, Side::Sell, OrderType::Limit, 40, trades);
    check(trades.size() == 1 && trades[0].maker_order_id == 1,
          "In-place qty reduction must preserve FIFO priority (#1 filled before #2)");

    // 2. Slow path (qty increase): add #3 (10 @ 100) behind #2, then increase #2 from 15 -> 25
    //    #2 must lose priority and move behind #3!
    trades.clear();
    book.add_order(3, 100 * kPriceScale, 10, Side::Buy, OrderType::Limit, 50, trades);
    OrderStatus m2 = book.modify_order(2, 100 * kPriceScale, 25, 60, trades);
    check(m2 == OrderStatus::New, "Qty increase should cancel and re-add as New");
    check(book.bid_volume_at(100 * kPriceScale) == 35, "Volume should now be 10 (#3) + 25 (#2)");

    // Selling 10 @ 100 must now hit #3 first, proving #2 moved to the back
    book.add_order(11, 100 * kPriceScale, 10, Side::Sell, OrderType::Limit, 70, trades);
    check(trades.size() == 1 && trades[0].maker_order_id == 3,
          "Increasing qty must send order to back of FIFO queue (#3 filled before #2)");

    // 3. Slow path (price change that crosses the spread): add ask #20 (10 @ 105), raise bid #2 to 105
    trades.clear();
    book.add_order(20, 105 * kPriceScale, 10, Side::Sell, OrderType::Limit, 80, trades);
    OrderStatus m3 = book.modify_order(2, 105 * kPriceScale, 25, 90, trades);
    check(m3 == OrderStatus::PartiallyFilled, "Crossing price modify should match 10 and rest 15");
    check(trades.size() == 1 && trades[0].maker_order_id == 20 && trades[0].quantity == 10,
          "Modified bid #2 should match resting ask #20");
    check(!book.best_ask().has_value(), "Ask #20 should be fully filled");
    check(book.best_bid() == 105 * kPriceScale && book.bid_volume_at(105 * kPriceScale) == 15,
          "Leftover 15 of #2 should rest at 105");
}

}  // namespace

int main() {
    test_market_orders();
    test_ioc_orders();
    test_fok_orders();
    test_modify_order();
    std::cout << "All Day 3 OrderTypes & Modify tests passed!\n";
    return 0;
}