#pragma once

#include "matching_engine.hpp"
#include "order_queue.hpp"
#include <chrono>
#include <memory>
#include <random>
#include <thread>

namespace mini {
using Clock = std::chrono::steady_clock;
struct StockSnapshot {
    Price last;
    std::vector<Level> bids, asks;
    std::vector<Trade> trades;
};
struct ProcessingEvent {
    std::uint64_t sequence;
    Order order;
    Execution result;
    bool manual, rejected;
    std::int64_t latency_ns;
};
struct Snapshot {
    bool running;
    int speed, traders;
    std::uint64_t orders, trades;
    std::size_t rate, queue_depth, queue_capacity;
    int configured_traders;
    unsigned seed;
    std::uint64_t submitted, rejected, executed_orders, session, revision;
    std::int64_t elapsed_ms;
    std::vector<std::int64_t> samples_ns;
    std::vector<ProcessingEvent> events;
    double average_us, p99_us;
    std::array<StockSnapshot, stocks.size()> markets;
};
struct Latency {
    double average_us, p99_us;
};
Latency summarize(std::vector<std::int64_t> nanoseconds);

// All traders share reference prices but have independent random streams.
class OrderFlow {
public:
    OrderFlow(int traders, unsigned seed);
    Order next(int trader);
    void ensure_streams(int traders);
private:
    unsigned seed_;
    std::vector<std::mt19937> streams_;
    std::array<Price, stocks.size()> reference_;
};
void seed_books(MatchingEngine& engine);

class MarketSimulator {
public:
    MarketSimulator(int traders, unsigned seed, int speed);
    ~MarketSimulator();
    void start();
    void pause();
    void reset();
    void set_speed(int speed);
    void set_workload(int traders, int speed);
    Execution submit_manual(Order order);
    Snapshot snapshot();
private:
    void trade(int trader);
    void match();
    void drain(); // Caller holds schedule_mutex_, preventing new submissions.
    void stop_workers();

    int trader_count_;
    const unsigned seed_;
    OrderFlow flow_;
    OrderQueue incoming_{256};
    std::mutex schedule_mutex_;
    std::condition_variable turn_;
    int speed_;
    bool running_ = false, stopping_ = false;
    std::uint64_t submitted_ = 0, generated_ = 0;
    std::uint64_t session_ = 1, revision_ = 0;
    Clock::time_point session_start_ = Clock::now();
    Clock::time_point next_order_{};

    std::mutex market_mutex_;
    std::condition_variable caught_up_;
    std::unique_ptr<MatchingEngine> engine_;
    std::uint64_t processed_ = 0, rejected_ = 0, executed_orders_ = 0;
    std::deque<ProcessingEvent> events_;
    std::deque<std::int64_t> latencies_;
    std::deque<Clock::time_point> completions_;
    std::deque<std::pair<int, OrderId>> recent_orders_;
    std::thread matcher_;
    std::vector<std::thread> traders_;
};
} // namespace mini
