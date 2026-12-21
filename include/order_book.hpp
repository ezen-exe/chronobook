#pragma once

#include "types.hpp"
#include "order_pool.hpp"
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>
#include <cassert>
#include <cstddef>
#include <cstdint>


namespace chronobook
{
    struct PriceLevel {
        Price price{0};
        Order* head{nullptr};
        Order* tail{nullptr};
        std::uint64_t total_volume{0};
        std::size_t order_count{0};

        void push_back(Order* order) noexcept{
            assert(order!=nullptr && "Invalid Order");

            order->next = nullptr;
            order->prev = tail;
            if(tail == nullptr) {
                head = order;
            }
            else{
                tail->next = order;
            }
            tail = order;
            total_volume += order->remaining_qty;
            order_count++;
        }
        
        void remove(Order* order) noexcept{
            assert(order!=nullptr && "Invalid Order");
            assert(order_count > 0 && "Removing from empty PriceLevel");

            if(order->prev != nullptr){
                order->prev->next = order->next;
            }
            else{
                head = head->next;
            }

            if(order->next != nullptr){
                order->next->prev = order->prev;
            }
            else{
                tail = tail->prev;
            }
            order->prev = nullptr;
            order->next = nullptr;
            total_volume -= order->remaining_qty;
            order_count--;
        }

        [[nodiscard]] Order* pop_front() noexcept{
            if(head == nullptr) return nullptr;

            Order* front = head;
            remove(front);
            return front;
        }

        void reduce_volume(Quantity filled_qty) noexcept{
            assert(filled_qty <= total_volume && "Total Volume cannot be negative");
            total_volume -= filled_qty;
        }
        [[nodiscard]] bool empty() const noexcept{
            return head == nullptr;
        }
    };

    class OrderBook{
        
        public:
        explicit OrderBook(std::size_t max_orders = 100'000);
        using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
        using AskMap = std::map<Price, PriceLevel>;
        
        OrderBook(const OrderBook&) = delete;
        OrderBook& operator=(const OrderBook&) = delete;
        OrderBook(OrderBook&&) = delete;
        OrderBook& operator=(OrderBook&&) = delete;

        OrderStatus add_order(OrderId id, Price price, Quantity qty, Side side, OrderType type, Timestamp ts, std::vector<Trade>& trades);
        bool cancel_order(OrderId id);
        OrderStatus modify_order(OrderId id,
                         Price new_price,
                         Quantity new_qty,
                         Timestamp ts,
                         std::vector<Trade>& trades);

        [[nodiscard]] std::optional<Price> best_bid() const noexcept;
        [[nodiscard]] std::optional<Price> best_ask() const noexcept;
        [[nodiscard]] std::uint64_t bid_volume_at(Price price) const noexcept;
        [[nodiscard]] std::uint64_t ask_volume_at(Price price) const noexcept;
        [[nodiscard]] std::size_t active_order_count() const noexcept;
        [[nodiscard]] bool has_order(OrderId id) const noexcept;
        [[nodiscard]] const BidMap& bids() const noexcept { return bids_; }
        [[nodiscard]] const AskMap& asks() const noexcept { return asks_; }

        private:

        BidMap bids_;
        AskMap asks_;
        void match_buy(Order& incoming, std::vector<Trade>& trades);
        void match_sell(Order& incoming, std::vector<Trade>& trades);
        OrderStatus rest_order(const Order& incoming);
        [[nodiscard]] bool can_fill_completely(const Order& incoming) const noexcept;
        OrderPool pool_;
        std::unordered_map<OrderId, Order*> order_lookup_;
    };
} // namespace chronobook
