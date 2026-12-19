#pragma once

#include "types.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace chronobook
{
    

    class OrderPool {
        public:
        explicit OrderPool(std::size_t capacity)
        : pool_(capacity), capacity_(capacity) {
            link_all_free();
        }

        OrderPool(const OrderPool&) = delete;
        OrderPool& operator=(const OrderPool&) = delete;
        OrderPool(OrderPool&&) = delete;
        OrderPool& operator=(OrderPool&&) = delete;

        [[nodiscard]] Order* allocate(OrderId id, Price price, Quantity qty, Side side, OrderType type, Timestamp enqueue_ts = 0) noexcept{
            if(free_head_ == nullptr) return nullptr;
            Order* newOrder = free_head_;
            free_head_ = newOrder->next;
            newOrder->prev = nullptr;
            newOrder->next = nullptr;
            newOrder->id = id;
            newOrder->price = price;
            newOrder->enqueue_ts = enqueue_ts;
            newOrder->initial_qty = qty;
            newOrder->remaining_qty = qty;
            newOrder->side = side;
            newOrder->type = type;
            newOrder->status = OrderStatus::New;
            newOrder->active = true;
            active_count_++;
            return newOrder;
        }

        [[nodiscard]] bool owns(const Order* order) const noexcept {
            if (pool_.empty() || order == nullptr) {
                return false;
            }
            const Order* begin = pool_.data();
            const Order* end = begin + capacity_;
            const bool in_range = std::greater_equal<const Order*>{}(order, begin) &&
                                std::less<const Order*>{}(order, end);
            if (!in_range) {
                return false;
            }
            const auto byte_offset =
                reinterpret_cast<std::uintptr_t>(order) -
                reinterpret_cast<std::uintptr_t>(begin);
            return (byte_offset % sizeof(Order)) == 0;
        }

        void deallocate(Order* order) noexcept{

            if(order == nullptr) return;

            assert(owns(order) && "Order does not belong to this OrderPool");
            assert(order->active && "Double deallocate detected");
            assert(order->active && "Double deallocate detected");
            
            order->active = false;
            order->prev = nullptr;
            order->next = free_head_;
            free_head_ = order;
            active_count_ = active_count_-1;
        } 
        void reset() noexcept{
            link_all_free();
        }

        [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
        [[nodiscard]] std::size_t active_count() const noexcept { return active_count_; }
        [[nodiscard]] std::size_t available_count() const noexcept { return capacity_ - active_count_; }
        [[nodiscard]] bool empty() const noexcept { return active_count_ == 0; }
        [[nodiscard]] bool full() const noexcept { return free_head_ == nullptr; }

        private:
        std::vector<Order> pool_;
        Order* free_head_{nullptr};
        std::size_t capacity_ {0};
        std::size_t active_count_{0};

        void link_all_free() noexcept{
            active_count_ = 0;
            if(capacity_ == 0){
                free_head_ = nullptr;
            }
            else{
                for(std::size_t i = 0; i < capacity_-1; ++i){
                    pool_[i].next = &pool_[i+1];
                    pool_[i].prev = nullptr;
                    pool_[i].active = false;
                }
                pool_[capacity_-1].next = nullptr;
                pool_[capacity_-1].prev = nullptr;
                pool_[capacity_-1].active = false;
                free_head_ = &pool_[0];
            }
        }
    };
} // namespace chronobook
