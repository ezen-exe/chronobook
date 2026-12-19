#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace chronobook{

    using OrderId = std::uint64_t;
    using Price = std::uint64_t;
    using Timestamp = std::uint64_t;
    using Quantity = std::uint32_t;

    inline constexpr std::size_t kCacheLineSize = 64; // constexpr: Allows the function to be evaluated at compile time if used on compile-time data, while still working normally at runtime.
    inline constexpr Price kPriceScale = 10'000; //inline tells the linker "this is one shared constant across the whole program—don't complain about duplicate definitions."

    enum class Side : std::uint8_t {
        Buy = 0, 
        Sell = 1,
    };

    enum class OrderType : std::uint8_t {
        Limit = 0, 
        Market = 1,
        IOC = 2, // Immediate or Cancel
        FOK = 3, // Fill or Kill
    };

    enum class OrderAction : std::uint8_t {
        Add = 0,
        Cancel = 1,
        Modify = 2,
    };

    enum class OrderStatus : std::uint8_t {
        New             = 0,
        PartiallyFilled = 1,
        Filled          = 2,
        Cancelled       = 3,
        Rejected        = 4,
    };

    // Hot-path order node stored contiguously inside OrderPool and threaded
    // directly into PriceLevel's intrusive doubly linked list.

    struct alignas(kCacheLineSize) Order{
        Order* prev{nullptr};
        Order* next{nullptr};
        OrderId id{0};
        Price price{0};
        Timestamp enqueue_ts{0};
        Quantity initial_qty{0};
        Quantity remaining_qty{0};
        Side side{Side::Buy};
        OrderType type{OrderType::Limit};
        OrderStatus status{OrderStatus::New};
        bool active{false};

        [[nodiscard]] constexpr bool is_filled() const noexcept {  //[[nodiscard]]: Tells the compiler to print a warning if someone calls
            return remaining_qty == 0;
        }
        //const (after the parentheses): Promises that calling is_filled() will never modify any field inside Order
        //noexcept: Promises this function will never throw a C++ exception.
    };
    
    static_assert(sizeof(Order) == kCacheLineSize,
                "Order must fit cleanly within one 64-byte cache line.");
    static_assert(alignof(Order) == kCacheLineSize,
                "Order must be 64-byte aligned.");

    // Emitted on every resting-vs-incoming execution.
    struct Trade {
        OrderId maker_order_id{0};
        OrderId taker_order_id{0};
        Price price{0};
        Timestamp match_ts{0};
        Quantity quantity{0};
        Side taker_side{Side::Buy};
    };

    static_assert(std::is_trivially_copyable_v<Trade>,
                "Trade must be trivially copyable.");

    // Fixed 32-byte binary message shared by the feed reader and SPSC ring buffer.
    struct TickMessage {
        Timestamp enqueue_ts{0};
        OrderId order_id{0};
        Price price{0};
        Quantity quantity{0};
        OrderAction action{OrderAction::Add};
        Side side{Side::Buy};
        OrderType type{OrderType::Limit};
        std::uint8_t reserved{0};
    };

    static_assert(sizeof(TickMessage) == 32,
                "TickMessage must be exactly 32 bytes with zero hidden padding.");
    static_assert(std::is_trivially_copyable_v<TickMessage>,
                "TickMessage must be trivially copyable.");

}  // namespace chronobook

