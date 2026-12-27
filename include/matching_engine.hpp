#pragma once

#include "order_book.hpp"
#include "spsc_queue.hpp"
#include "types.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

namespace chronobook {

[[nodiscard]] inline Timestamp now_ns() noexcept {
    using namespace std::chrono;
    return static_cast<Timestamp>(
        duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}

class MatchingEngine {
public:
    static constexpr std::size_t kQueueCapacity = 65536;

    explicit MatchingEngine(std::size_t max_orders = 100'000);
    ~MatchingEngine();

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;
    MatchingEngine(MatchingEngine&&) = delete;
    MatchingEngine& operator=(MatchingEngine&&) = delete;

    // Call before start() to pre-allocate optional diagnostics buffers
    void enable_trade_log(std::size_t reserve_count);
    void enable_latency_tracking(std::size_t reserve_count);

    // Lifecycle
    void start(int worker_core_id = -1);
    void stop();  // Signals shutdown, drains all queued ticks, and joins worker thread

    // Producer-side API (call ONLY from a single producer thread)
    [[nodiscard]] bool try_submit(const TickMessage& msg) noexcept;
    void submit(const TickMessage& msg) noexcept;

    // Safe to inspect at any time
    [[nodiscard]] std::uint64_t processed_ticks() const noexcept;
    [[nodiscard]] std::uint64_t total_trades() const noexcept;

    // Call ONLY after stop() so the worker thread is no longer mutating state
    [[nodiscard]] const OrderBook& book() const noexcept { return book_; }
    [[nodiscard]] const std::vector<Trade>& trade_log() const noexcept { return trade_log_; }
    [[nodiscard]] const std::vector<std::uint64_t>& latencies_ns() const noexcept { return latencies_ns_; }

private:
    void run();
    void process_tick(const TickMessage& msg);

    OrderBook book_;
    SPSCQueue<TickMessage, kQueueCapacity> queue_;
    std::vector<Trade> scratch_trades_;
    std::vector<Trade> trade_log_;
    std::vector<std::uint64_t> latencies_ns_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> processed_ticks_{0};
    std::atomic<std::uint64_t> total_trades_{0};
    bool record_trades_{false};
    bool record_latencies_{false};
    int worker_core_id_{-1};
};

}  // namespace chronobook