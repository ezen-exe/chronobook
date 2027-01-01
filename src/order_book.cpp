#include "order_book.hpp"
#include <algorithm>

namespace chronobook {

OrderBook::OrderBook(std::size_t max_orders)
    : pool_(max_orders), order_lookup_(max_orders) {}

std::optional<Price> OrderBook::best_bid() const noexcept {
    return bids_.best_price();
}

std::optional<Price> OrderBook::best_ask() const noexcept {
    return asks_.best_price();
}

std::uint64_t OrderBook::bid_volume_at(Price price) const noexcept {
    const PriceLevel* level = bids_.find(price);
    return (level != nullptr) ? level->total_volume : 0;
}

std::uint64_t OrderBook::ask_volume_at(Price price) const noexcept {
    const PriceLevel* level = asks_.find(price);
    return (level != nullptr) ? level->total_volume : 0;
}

std::size_t OrderBook::active_order_count() const noexcept {
    return order_lookup_.size();
}

bool OrderBook::has_order(OrderId id) const noexcept {
    return order_lookup_.contains(id);
}

OrderStatus OrderBook::rest_order(const Order& incoming) {
    Order* it = pool_.allocate(incoming.id,
                               incoming.price,
                               incoming.remaining_qty,
                               incoming.side,
                               incoming.type,
                               incoming.enqueue_ts);
    if (it == nullptr) {
        return OrderStatus::Rejected;
    }

    it->initial_qty = incoming.initial_qty;
    it->status = incoming.status;

    PriceLevel& level = (it->side == Side::Buy)
                            ? bids_.get_or_create(it->price)
                            : asks_.get_or_create(it->price);
    level.push_back(it);

    (void)order_lookup_.insert(it->id, it);

    return it->status;
}

void OrderBook::match_buy(Order& incoming, std::vector<Trade>& trades) {
    while (incoming.remaining_qty > 0 && !asks_.empty()) {
        PriceLevel& level = asks_.best_level();

        if (incoming.type != OrderType::Market && level.price > incoming.price) {
            break;
        }
        while (incoming.remaining_qty > 0 && !level.empty()) {
            Order* maker = level.head;
            Quantity fill_qty = std::min(incoming.remaining_qty, maker->remaining_qty);

            trades.push_back(Trade{
                .maker_order_id = maker->id,
                .taker_order_id = incoming.id,
                .price          = maker->price,
                .match_ts       = incoming.enqueue_ts,
                .quantity       = fill_qty,
                .taker_side     = Side::Buy,
            });

            incoming.remaining_qty -= fill_qty;
            maker->remaining_qty -= fill_qty;
            level.reduce_volume(fill_qty);

            if (maker->is_filled()) {
                maker->status = OrderStatus::Filled;
                Order* filled = level.pop_front();
                (void)order_lookup_.erase(filled->id);
                pool_.deallocate(filled);
            } else {
                maker->status = OrderStatus::PartiallyFilled;
            }
        }
        if (level.empty()) {
            asks_.pop_best();
        }
    }
}

void OrderBook::match_sell(Order& incoming, std::vector<Trade>& trades) {
    while (incoming.remaining_qty > 0 && !bids_.empty()) {
        PriceLevel& level = bids_.best_level();

        if (incoming.type != OrderType::Market && level.price < incoming.price) {
            break;
        }
        while (incoming.remaining_qty > 0 && !level.empty()) {
            Order* maker = level.head;
            Quantity fill_qty = std::min(incoming.remaining_qty, maker->remaining_qty);

            trades.push_back(Trade{
                .maker_order_id = maker->id,
                .taker_order_id = incoming.id,
                .price          = maker->price,
                .match_ts       = incoming.enqueue_ts,
                .quantity       = fill_qty,
                .taker_side     = Side::Sell,
            });

            incoming.remaining_qty -= fill_qty;
            maker->remaining_qty -= fill_qty;
            level.reduce_volume(fill_qty);

            if (maker->is_filled()) {
                maker->status = OrderStatus::Filled;
                Order* filled = level.pop_front();
                (void)order_lookup_.erase(filled->id);
                pool_.deallocate(filled);
            } else {
                maker->status = OrderStatus::PartiallyFilled;
            }
        }
        if (level.empty()) {
            bids_.pop_best();
        }
    }
}

OrderStatus OrderBook::add_order(OrderId id,
                                 Price price,
                                 Quantity qty,
                                 Side side,
                                 OrderType type,
                                 Timestamp ts,
                                 std::vector<Trade>& trades) {
    if (qty == 0 || order_lookup_.contains(id)) {
        return OrderStatus::Rejected;
    }

    Order incoming{};
    incoming.id = id;
    incoming.enqueue_ts = ts;
    incoming.price = price;
    incoming.initial_qty = qty;
    incoming.remaining_qty = qty;
    incoming.side = side;
    incoming.type = type;
    incoming.status = OrderStatus::New;

    if (type == OrderType::FOK && !can_fill_completely(incoming)) {
        return OrderStatus::Cancelled;
    }

    if (side == Side::Buy) {
        match_buy(incoming, trades);
    } else {
        match_sell(incoming, trades);
    }

    if (incoming.is_filled()) {
        return OrderStatus::Filled;
    }

    if (type == OrderType::Market || type == OrderType::IOC || type == OrderType::FOK) {
        return OrderStatus::Cancelled;
    }

    if (incoming.remaining_qty < incoming.initial_qty) {
        incoming.status = OrderStatus::PartiallyFilled;
    }
    return rest_order(incoming);
}

bool OrderBook::cancel_order(OrderId id) {
    Order* order = order_lookup_.find(id);
    if (order == nullptr) {
        return false;
    }

    if (order->side == Side::Buy) {
        PriceLevel* level = bids_.find(order->price);
        if (level != nullptr) {
            level->remove(order);
            if (level->empty()) {
                bids_.erase_level(level);
            }
        }
    } else {
        PriceLevel* level = asks_.find(order->price);
        if (level != nullptr) {
            level->remove(order);
            if (level->empty()) {
                asks_.erase_level(level);
            }
        }
    }

    order->status = OrderStatus::Cancelled;
    (void)order_lookup_.erase(id);
    pool_.deallocate(order);
    return true;
}

bool OrderBook::can_fill_completely(const Order& incoming) const noexcept {
    std::uint64_t available = 0;

    if (incoming.side == Side::Buy) {
        for (auto it = asks_.rbegin(); it != asks_.rend(); ++it) {
            if (it->price > incoming.price) {
                break;
            }
            available += it->total_volume;
            if (available >= incoming.remaining_qty) {
                return true;
            }
        }
    } else {
        for (auto it = bids_.rbegin(); it != bids_.rend(); ++it) {
            if (it->price < incoming.price) {
                break;
            }
            available += it->total_volume;
            if (available >= incoming.remaining_qty) {
                return true;
            }
        }
    }
    return false;
}

OrderStatus OrderBook::modify_order(OrderId id,
                                    Price new_price,
                                    Quantity new_qty,
                                    Timestamp ts,
                                    std::vector<Trade>& trades) {
    if (new_qty == 0) {
        return OrderStatus::Rejected;
    }

    Order* order = order_lookup_.find(id);
    if (order == nullptr) {
        return OrderStatus::Rejected;
    }

    if (new_price == order->price && new_qty <= order->remaining_qty) {
        Quantity diff = order->remaining_qty - new_qty;

        PriceLevel* level = (order->side == Side::Buy)
                                ? bids_.find(order->price)
                                : asks_.find(order->price);
        if (level != nullptr) {
            level->reduce_volume(diff);
        }
        order->remaining_qty = new_qty;
        return order->status;
    } else {
        Side side = order->side;
        OrderType type = order->type;
        cancel_order(id);
        return add_order(id, new_price, new_qty, side, type, ts, trades);
    }
}

}  // namespace chronobook