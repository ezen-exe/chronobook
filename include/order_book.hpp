#pragma once

#include "types.hpp"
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
} // namespace chronobook
