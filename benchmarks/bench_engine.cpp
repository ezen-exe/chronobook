#include "matching_engine.hpp"
#include "thread_utils.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string_view>
#include <vector>

namespace {

using namespace chronobook;
constexpr int kProducerCore = 2;
constexpr int kWorkerCore   = 4;
constexpr std::size_t kMaxOpenOrders = 32'768;  // 2x headroom over ~14.2k resting peak

std::vector<TickMessage> generate_workload(std::size_t count, std::uint64_t seed) {
    std::vector<TickMessage> ticks;
    ticks.reserve(count);

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> drift_dist(-1, 1);
    std::uniform_int_distribution<int> offset_dist(-4, 4);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    std::vector<OrderId> recent_ids;
    recent_ids.reserve(count);

    OrderId next_id = 1;
    std::int64_t mid_price = 100;

    for (std::size_t i = 0; i < count; ++i) {
        if ((i % 256) == 0) {
            mid_price = std::clamp<std::int64_t>(mid_price + drift_dist(rng), 80, 120);
        }

        const int op = op_dist(rng);
        const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
        const Price price = static_cast<Price>(mid_price + offset_dist(rng)) * kPriceScale;
        const Quantity qty = qty_dist(rng);

        if (op < 65 || recent_ids.empty()) {
            // 65% Limit Add
            const OrderId id = next_id++;
            recent_ids.push_back(id);
            ticks.push_back(TickMessage{
                .enqueue_ts = 0,
                .order_id   = id,
                .price      = price,
                .quantity   = qty,
                .action     = OrderAction::Add,
                .side       = side,
                .type       = OrderType::Limit,
                .reserved   = 0,
            });
        } else if (op < 75) {
            // 10% IOC Add
            ticks.push_back(TickMessage{
                .enqueue_ts = 0,
                .order_id   = next_id++,
                .price      = price,
                .quantity   = qty,
                .action     = OrderAction::Add,
                .side       = side,
                .type       = OrderType::IOC,
                .reserved   = 0,
            });
        } else if (op < 80) {
            // 5% Market Add
            ticks.push_back(TickMessage{
                .enqueue_ts = 0,
                .order_id   = next_id++,
                .price      = 0,
                .quantity   = qty,
                .action     = OrderAction::Add,
                .side       = side,
                .type       = OrderType::Market,
                .reserved   = 0,
            });
        } else if (op < 92) {
            // 12% Cancel recent resting order
            const std::size_t window = std::min<std::size_t>(recent_ids.size(), 2048);
            std::uniform_int_distribution<std::size_t> pick(recent_ids.size() - window,
                                                            recent_ids.size() - 1);
            ticks.push_back(TickMessage{
                .enqueue_ts = 0,
                .order_id   = recent_ids[pick(rng)],
                .price      = 0,
                .quantity   = 0,
                .action     = OrderAction::Cancel,
                .side       = side,
                .type       = OrderType::Limit,
                .reserved   = 0,
            });
        } else {
            // 8% Modify recent resting order
            const std::size_t window = std::min<std::size_t>(recent_ids.size(), 2048);
            std::uniform_int_distribution<std::size_t> pick(recent_ids.size() - window,
                                                            recent_ids.size() - 1);
            ticks.push_back(TickMessage{
                .enqueue_ts = 0,
                .order_id   = recent_ids[pick(rng)],
                .price      = price,
                .quantity   = qty,
                .action     = OrderAction::Modify,
                .side       = side,
                .type       = OrderType::Limit,
                .reserved   = 0,
            });
        }
    }

    return ticks;
}

std::uint64_t percentile(const std::vector<std::uint64_t>& sorted, double p) {
    if (sorted.empty()) {
        return 0;
    }
    const std::size_t idx = static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1));
    return sorted[idx];
}

void print_latency_report(std::string_view title, std::vector<std::uint64_t> samples) {
    std::sort(samples.begin(), samples.end());
    const double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    const double mean = samples.empty() ? 0.0 : (sum / static_cast<double>(samples.size()));

    std::cout << "  " << title << " (" << samples.size() << " samples)\n"
              << "    Mean  : " << std::fixed << std::setprecision(1) << mean << " ns\n"
              << "    p50   : " << percentile(samples, 0.50) << " ns\n"
              << "    p90   : " << percentile(samples, 0.90) << " ns\n"
              << "    p99   : " << percentile(samples, 0.99) << " ns\n"
              << "    p99.9 : " << percentile(samples, 0.999) << " ns\n"
              << "    Max   : " << samples.back() << " ns\n";
}

void run_single_thread_benchmark(const std::vector<TickMessage>& ticks) {
    std::cout << "\n[1] Single-Threaded OrderBook Core\n";

    // Warm-up caches and branch predictors
    {
        OrderBook warmup_book(100'000);
        std::vector<Trade> trades;
        trades.reserve(64);
        const std::size_t warmup_n = std::min<std::size_t>(ticks.size(), 50'000);
        for (std::size_t i = 0; i < warmup_n; ++i) {
            trades.clear();
            const auto& m = ticks[i];
            if (m.action == OrderAction::Add) {
                (void)warmup_book.add_order(m.order_id, m.price, m.quantity, m.side, m.type, i, trades);
            } else if (m.action == OrderAction::Cancel) {
                (void)warmup_book.cancel_order(m.order_id);
            } else {
                (void)warmup_book.modify_order(m.order_id, m.price, m.quantity, i, trades);
            }
        }
    }

    // Pass A: Pure throughput (no clock calls inside the hot loop)
    OrderBook book(kMaxOpenOrders);
    std::vector<Trade> trades;
    trades.reserve(64);
    std::uint64_t total_trades = 0;

    const Timestamp t0 = now_ns();
    for (std::size_t i = 0; i < ticks.size(); ++i) {
        trades.clear();
        const auto& m = ticks[i];
        switch (m.action) {
            case OrderAction::Add:
                (void)book.add_order(m.order_id, m.price, m.quantity, m.side, m.type, i, trades);
                break;
            case OrderAction::Cancel:
                (void)book.cancel_order(m.order_id);
                break;
            case OrderAction::Modify:
                (void)book.modify_order(m.order_id, m.price, m.quantity, i, trades);
                break;
        }
        total_trades += trades.size();
    }
    const Timestamp t1 = now_ns();

    const double elapsed_sec = static_cast<double>(t1 - t0) / 1e9;
    const double throughput = static_cast<double>(ticks.size()) / elapsed_sec;
    const double avg_ns = static_cast<double>(t1 - t0) / static_cast<double>(ticks.size());

    std::cout << "  Ticks      : " << ticks.size() << '\n'
              << "  Trades     : " << total_trades << '\n'
              << "  Resting    : " << book.active_order_count() << '\n'
              << "  Elapsed    : " << std::fixed << std::setprecision(4) << elapsed_sec << " s\n"
              << "  Throughput : " << std::fixed << std::setprecision(2) << (throughput / 1e6)
              << " M orders/sec\n"
              << "  Avg / tick : " << std::fixed << std::setprecision(1) << avg_ns << " ns\n";

    // Pass B: Per-order latency distribution (200k sample)
    constexpr std::size_t kLatencyN = 200'000;
    OrderBook lat_book(kMaxOpenOrders);
    std::vector<std::uint64_t> latencies;
    latencies.reserve(kLatencyN);

    for (std::size_t i = 0; i < kLatencyN; ++i) {
        trades.clear();
        const auto& m = ticks[i];
        const Timestamp start = now_ns();
        switch (m.action) {
            case OrderAction::Add:
                (void)lat_book.add_order(m.order_id, m.price, m.quantity, m.side, m.type, i, trades);
                break;
            case OrderAction::Cancel:
                (void)lat_book.cancel_order(m.order_id);
                break;
            case OrderAction::Modify:
                (void)lat_book.modify_order(m.order_id, m.price, m.quantity, i, trades);
                break;
        }
        const Timestamp end = now_ns();
        latencies.push_back(end - start);
    }

    print_latency_report("Core OrderBook Per-Tick Latency", std::move(latencies));
}

void run_threaded_throughput_benchmark(const std::vector<TickMessage>& ticks) {
    std::cout << "\n[2] Two-Thread MatchingEngine Throughput (SPSCQueue -> OrderBook)\n";

    MatchingEngine engine(kMaxOpenOrders);
    engine.start(kWorkerCore);

    const Timestamp t0 = now_ns();
    for (const auto& m : ticks) {
        engine.submit(m);
    }
    engine.stop();
    const Timestamp t1 = now_ns();

    const double elapsed_sec = static_cast<double>(t1 - t0) / 1e9;
    const double throughput = static_cast<double>(engine.processed_ticks()) / elapsed_sec;

    std::cout << "  Ticks      : " << engine.processed_ticks() << '\n'
              << "  Trades     : " << engine.total_trades() << '\n'
              << "  Resting    : " << engine.book().active_order_count() << '\n'
              << "  Elapsed    : " << std::fixed << std::setprecision(4) << elapsed_sec << " s\n"
              << "  Throughput : " << std::fixed << std::setprecision(2) << (throughput / 1e6)
              << " M orders/sec\n";
}

void run_threaded_latency_benchmark(const std::vector<TickMessage>& ticks) {
    std::cout << "\n[3] Two-Thread End-to-End Latency (Paced @ 500k ticks/sec)\n";

    constexpr std::size_t kWarmup = 5'000;
    constexpr std::size_t kMeasure = 50'000;
    constexpr std::uint64_t kPaceNs = 2'000;  // 2 us spacing avoids artificial queue backlog

    MatchingEngine engine(kWarmup + kMeasure + 1024);
    engine.enable_latency_tracking(kWarmup + kMeasure);
    engine.start(kWorkerCore);

    for (std::size_t i = 0; i < kWarmup + kMeasure; ++i) {
        TickMessage msg = ticks[i];
        msg.enqueue_ts = now_ns();
        engine.submit(msg);

        const Timestamp next_tick = msg.enqueue_ts + kPaceNs;
        while (now_ns() < next_tick) {
            cpu_pause();
        }
    }

    engine.stop();

    // Drop the warm-up prefix so we report steady-state latency
    const auto& raw = engine.latencies_ns();
    std::vector<std::uint64_t> steady_state(raw.begin() + static_cast<std::ptrdiff_t>(kWarmup),
                                            raw.end());
    print_latency_report("End-to-End (Submit -> SPSC -> Match)", std::move(steady_state));
}

}  // namespace

int main() {
    const bool pinned = pin_current_thread(kProducerCore);
    constexpr std::size_t kWorkloadSize = 1'000'000;

    std::cout << "=== ChronoBook Benchmark Suite ===\n"
            << "Thread Affinity: Producer -> Core " << kProducerCore
            << (pinned ? " (pinned)" : " (unpinned)")
            << ", Worker -> Core " << kWorkerCore << '\n'
            << "Generating " << kWorkloadSize << " mixed ticks...\n";
    const auto workload = generate_workload(kWorkloadSize, 2026);

    run_single_thread_benchmark(workload);
    run_threaded_throughput_benchmark(workload);
    run_threaded_latency_benchmark(workload);

    return 0;
}