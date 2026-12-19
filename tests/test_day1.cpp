#include "order_book.hpp"
#include "order_pool.hpp"
#include "types.hpp"

#include <cstdlib>
#include <iostream>

namespace {

using namespace chronobook;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_order_pool() {
    OrderPool pool(3);

    check(pool.capacity() == 3, "Pool capacity should be 3");
    check(pool.empty(), "New pool should be empty");
    check(!pool.full(), "New pool should not be full");
    check(pool.available_count() == 3, "All 3 slots should be available");

    Order* o1 = pool.allocate(1, 100 * kPriceScale, 10, Side::Buy, OrderType::Limit, 1000);
    Order* o2 = pool.allocate(2, 100 * kPriceScale, 20, Side::Buy, OrderType::Limit, 2000);
    Order* o3 = pool.allocate(3, 101 * kPriceScale, 30, Side::Sell, OrderType::Limit, 3000);

    check(o1 != nullptr && o2 != nullptr && o3 != nullptr, "First 3 allocations should succeed");
    check(pool.owns(o1) && pool.owns(o2) && pool.owns(o3), "Pool should own allocated orders");
    check(pool.full(), "Pool should be full after 3 allocations");
    check(pool.active_count() == 3, "Active count should be 3");
    check(pool.available_count() == 0, "Available count should be 0");

    // Exhausted pool must return nullptr
    Order* overflow = pool.allocate(4, 102 * kPriceScale, 40, Side::Buy, OrderType::Limit, 4000);
    check(overflow == nullptr, "Allocation on full pool should return nullptr");

    // Deallocate middle order and verify LIFO slot reuse + clean field reset
    o2->status = OrderStatus::PartiallyFilled;
    o2->remaining_qty = 5;
    pool.deallocate(o2);

    check(!o2->active, "Deallocated order should be inactive");
    check(!pool.full(), "Pool should no longer be full");
    check(pool.active_count() == 2, "Active count should drop to 2");
    check(pool.available_count() == 1, "Available count should rise to 1");

    Order* o4 = pool.allocate(4, 105 * kPriceScale, 50, Side::Sell, OrderType::IOC, 5000);
    check(o4 == o2, "LIFO free list should reuse the most recently freed slot");
    check(o4->id == 4 && o4->remaining_qty == 50 && o4->initial_qty == 50,
          "Recycled slot fields should be overwritten");
    check(o4->status == OrderStatus::New && o4->active, "Recycled slot status/active should reset");
    check(o4->prev == nullptr && o4->next == nullptr, "Recycled slot links should be null");

    // Reset should reclaim all slots
    pool.reset();
    check(pool.empty(), "Pool should be empty after reset");
    check(pool.active_count() == 0, "Active count should be 0 after reset");
    check(pool.available_count() == 3, "Available count should be 3 after reset");

    // Nullptr deallocate should be a safe no-op
    pool.deallocate(nullptr);
    check(pool.empty(), "Deallocating nullptr should not alter pool state");
}

void test_price_level() {
    OrderPool pool(5);
    PriceLevel level{};
    level.price = 150 * kPriceScale;

    check(level.empty(), "New PriceLevel should be empty");
    check(level.pop_front() == nullptr, "pop_front on empty level should return nullptr");

    Order* o1 = pool.allocate(101, level.price, 10, Side::Buy, OrderType::Limit);
    Order* o2 = pool.allocate(102, level.price, 25, Side::Buy, OrderType::Limit);
    Order* o3 = pool.allocate(103, level.price, 15, Side::Buy, OrderType::Limit);

    level.push_back(o1);
    level.push_back(o2);
    level.push_back(o3);

    check(!level.empty(), "Level should not be empty after pushes");
    check(level.order_count == 3, "Order count should be 3");
    check(level.total_volume == 50, "Total volume should be 50");
    check(level.head == o1 && level.tail == o3, "Head/tail should match FIFO ends");
    check(o1->prev == nullptr && o1->next == o2, "o1 links incorrect");
    check(o2->prev == o1 && o2->next == o3, "o2 links incorrect");
    check(o3->prev == o2 && o3->next == nullptr, "o3 links incorrect");

    // 1. Remove from middle (o2)
    level.remove(o2);
    check(level.order_count == 2, "Order count should be 2 after middle removal");
    check(level.total_volume == 25, "Total volume should be 25 after middle removal");
    check(o1->next == o3 && o3->prev == o1, "Neighbors should bridge across removed middle node");
    check(o2->prev == nullptr && o2->next == nullptr, "Removed node links should be cleared");

    // 2. Partial fill volume reduction on front order (o1)
    o1->remaining_qty -= 4;
    level.reduce_volume(4);
    check(level.total_volume == 21, "Total volume should reflect partial fill");

    // 3. Remove tail (o3) while head (o1) remains
    level.remove(o3);
    check(level.order_count == 1, "Order count should be 1 after tail removal");
    check(level.total_volume == 6, "Total volume should match o1's remaining 6 shares");
    check(level.head == o1 && level.tail == o1, "o1 should now be both head and tail");
    check(o1->prev == nullptr && o1->next == nullptr, "Single remaining node should have null links");

    // 4. Push o2 back so we have [o1, o2], then pop_front (removes head)
    level.push_back(o2);
    check(level.head == o1 && level.tail == o2, "Head/tail should be [o1, o2]");

    Order* popped = level.pop_front();
    check(popped == o1, "pop_front should return o1");
    check(level.head == o2 && level.tail == o2, "o2 should remain as sole order");
    check(o2->prev == nullptr && o2->next == nullptr, "Remaining o2 links should be null");
    check(level.order_count == 1 && level.total_volume == 25, "Counts should match o2");

    // 5. Remove sole remaining order (o2)
    level.remove(o2);
    check(level.empty(), "Level should be empty after removing last order");
    check(level.head == nullptr && level.tail == nullptr, "Head and tail must be null when empty");
    check(level.order_count == 0 && level.total_volume == 0, "Counts must be zero when empty");
}

}  // namespace

int main() {
    test_order_pool();
    test_price_level();
    std::cout << "All Day 1 tests passed!\n";
    return 0;
}