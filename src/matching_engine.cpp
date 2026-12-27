#include "matching_engine.hpp"
#include "thread_utils.hpp"

namespace chronobook {

MatchingEngine::MatchingEngine(std::size_t max_orders) : book_(max_orders) {
    scratch_trades_.reserve(64);
}

MatchingEngine::~MatchingEngine() {
    stop();
}

void MatchingEngine::enable_trade_log(std::size_t reserve_count) {
    record_trades_ = true;
    trade_log_.clear();
    trade_log_.reserve(reserve_count);
}

void MatchingEngine::enable_latency_tracking(std::size_t reserve_count) {
    record_latencies_ = true;
    latencies_ns_.clear();
    latencies_ns_.reserve(reserve_count);
}

void MatchingEngine::start(int worker_core_id) {
    if (worker_.joinable()) {
        return;
    }
    worker_core_id_ = worker_core_id;
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&MatchingEngine::run, this);
}

void MatchingEngine::stop() {
    running_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool MatchingEngine::try_submit(const TickMessage& msg) noexcept {
    return queue_.try_push(msg);
}

void MatchingEngine::submit(const TickMessage& msg) noexcept {
    while (!queue_.try_push(msg)) {
        cpu_pause();
    }
}

std::uint64_t MatchingEngine::processed_ticks() const noexcept {
    return processed_ticks_.load(std::memory_order_acquire);
}

std::uint64_t MatchingEngine::total_trades() const noexcept {
    return total_trades_.load(std::memory_order_acquire);
}

void MatchingEngine::run() {
    TickMessage msg{};

    while (true) {
        if (queue_.try_pop(msg)) {
            process_tick(msg);
        } else if (!running_.load(std::memory_order_acquire)) {
            // Final drain after seeing running_ == false guarantees zero lost ticks
            while (queue_.try_pop(msg)) {
                process_tick(msg);
            }
            break;
        }
        else{
            cpu_pause();
        }
    }
}

void MatchingEngine::process_tick(const TickMessage& msg) {
    scratch_trades_.clear();

    switch (msg.action) {
        case OrderAction::Add:
            (void)book_.add_order(msg.order_id,
                                  msg.price,
                                  msg.quantity,
                                  msg.side,
                                  msg.type,
                                  msg.enqueue_ts,
                                  scratch_trades_);
            break;

        case OrderAction::Cancel:
            (void)book_.cancel_order(msg.order_id);
            break;

        case OrderAction::Modify:
            (void)book_.modify_order(msg.order_id,
                                     msg.price,
                                     msg.quantity,
                                     msg.enqueue_ts,
                                     scratch_trades_);
            break;
    }

    if (record_latencies_) {
        const Timestamp done_ts = now_ns();
        const std::uint64_t latency = (done_ts >= msg.enqueue_ts) ? (done_ts - msg.enqueue_ts) : 0;
        latencies_ns_.push_back(latency);
    }

    if (!scratch_trades_.empty()) {
        total_trades_.fetch_add(scratch_trades_.size(), std::memory_order_relaxed);
        if (record_trades_) {
            trade_log_.insert(trade_log_.end(), scratch_trades_.begin(), scratch_trades_.end());
        }
    }

    processed_ticks_.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace chronobook