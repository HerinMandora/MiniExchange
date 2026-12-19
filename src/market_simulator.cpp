#include "market_simulator.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace mini {
namespace {
void validate_speed(int speed) {
    if (speed < 1 || speed > 1000) throw std::invalid_argument("speed must be 1..1000");
}
}
OrderFlow::OrderFlow(int traders, unsigned seed) : seed_(seed) {
    ensure_streams(traders);
    for (std::size_t i = 0; i < stocks.size(); ++i) reference_[i] = stocks[i].opening;
}

void OrderFlow::ensure_streams(int traders) {
    if (traders < 1 || traders > 32) throw std::invalid_argument("traders must be 1..32");
    for (int i = static_cast<int>(streams_.size()); i < traders; ++i) {
        std::seed_seq stream_seed{seed_, static_cast<unsigned>(i)};
        streams_.emplace_back(stream_seed);
    }
}

Order OrderFlow::next(int trader) {
    auto& stream = streams_.at(trader);
    auto draw = [&](int low, int high) { return std::uniform_int_distribution<int>(low, high)(stream); };
    int stock = draw(0, static_cast<int>(stocks.size()) - 1);
    auto& mid = reference_[stock];
    mid = std::clamp(mid + draw(-1, 1), stocks[stock].opening / 2, stocks[stock].opening * 2);
    Side side = draw(0, 1) ? Side::buy : Side::sell;
    Type type = draw(0, 99) < 18 ? Type::market : Type::limit;
    int offset = draw(-3, 8);
    Price price = type == Type::market ? 0 : mid + (side == Side::buy ? -offset : offset);
    return {stock, side, type, price, draw(1, 20) * 5};
}

void seed_books(MatchingEngine& engine) {
    for (int i = 0; i < static_cast<int>(stocks.size()); ++i) {
        for (int depth = 1; depth <= 8; ++depth) {
            auto opening = stocks[i].opening;
            engine.submit({i, Side::buy, Type::limit, opening - depth * 2, 80 + depth * 15});
            engine.submit({i, Side::sell, Type::limit, opening + depth * 2, 80 + depth * 15});
        }
    }
}

Latency summarize(std::vector<std::int64_t> samples) {
    if (samples.empty()) return {};
    const double mean = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
    const auto index = samples.size() - samples.size() / 100 - 1; // nearest-rank P99
    std::nth_element(samples.begin(), samples.begin() + index, samples.end());
    return {mean / 1000.0, samples[index] / 1000.0};
}

MarketSimulator::MarketSimulator(int traders, unsigned seed, int speed)
    : trader_count_(traders), seed_(seed), flow_(traders, seed), speed_(speed),
      engine_(std::make_unique<MatchingEngine>()) {
    validate_speed(speed);
    seed_books(*engine_);
    traders_.reserve(32);
    matcher_ = std::thread(&MarketSimulator::match, this);
    try {
        for (int i = 0; i < traders; ++i)
            traders_.emplace_back(&MarketSimulator::trade, this, i);
    } catch (...) {
        stop_workers();
        throw;
    }
}

MarketSimulator::~MarketSimulator() { stop_workers(); }

void MarketSimulator::stop_workers() {
    {
        std::lock_guard lock(schedule_mutex_);
        stopping_ = true;
    }
    turn_.notify_all();
    incoming_.close(); // Matcher drains accepted orders before pop() returns empty.
    for (auto& trader : traders_) trader.join();
    matcher_.join();
}

void MarketSimulator::trade(int trader) {
    std::unique_lock lock(schedule_mutex_);
    while (!stopping_) {
        turn_.wait(lock, [&] {
            return stopping_ || (running_ && generated_ % trader_count_ == static_cast<unsigned>(trader));
        });
        if (stopping_) break;
        if (Clock::now() < next_order_) {
            turn_.wait_until(lock, next_order_);
            continue; // Recheck after a speed change, pause, reset or spurious wakeup.
        }
        incoming_.push(flow_.next(trader));
        ++submitted_;
        ++generated_;
        next_order_ = Clock::now() + std::chrono::microseconds(1'000'000 / speed_);
        turn_.notify_all();
    }
}

void MarketSimulator::match() {
    while (auto entry = incoming_.pop()) {
        const Order& order = entry->order;
        std::lock_guard lock(market_mutex_);
        Execution execution{};
        std::exception_ptr rejection;
        const auto begin = Clock::now();
        try {
            execution = engine_->submit(order);
        } catch (const std::invalid_argument&) {
            rejection = std::current_exception();
        }
        const auto end = Clock::now();
        latencies_.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count());
        if (latencies_.size() > 4096) latencies_.pop_front();
        completions_.push_back(end);
        while (completions_.front() <= end - std::chrono::seconds(1)) completions_.pop_front();

        if (rejection) {
            ++rejected_;
        } else {
            if (execution.filled > 0) ++executed_orders_;
            recent_orders_.emplace_back(order.stock, execution.id);
            if (recent_orders_.size() > 4096) {
                auto [stock, id] = recent_orders_.front();
                engine_->cancel(stock, id);
                recent_orders_.pop_front();
            }
        }
        events_.push_back({++processed_, order, execution, static_cast<bool>(entry->receipt),
                           static_cast<bool>(rejection), latencies_.back()});
        if (events_.size() > 32) events_.pop_front();
        if (entry->receipt) {
            if (rejection) entry->receipt->set_exception(rejection);
            else entry->receipt->set_value(execution);
        }
        caught_up_.notify_all();
    }
}

void MarketSimulator::start() {
    std::lock_guard lock(schedule_mutex_);
    if (!running_) {
        ++revision_;
        running_ = true;
        next_order_ = Clock::now();
        turn_.notify_all();
    }
}

void MarketSimulator::drain() {
    std::unique_lock lock(market_mutex_);
    caught_up_.wait(lock, [&] { return processed_ == submitted_; });
}

void MarketSimulator::pause() {
    std::lock_guard lock(schedule_mutex_);
    if (running_) ++revision_;
    running_ = false;
    turn_.notify_all();
    drain();
}

void MarketSimulator::reset() {
    std::lock_guard schedule(schedule_mutex_);
    running_ = false;
    turn_.notify_all();
    drain();
    std::lock_guard market(market_mutex_);
    flow_ = OrderFlow(trader_count_, seed_);
    engine_ = std::make_unique<MatchingEngine>();
    seed_books(*engine_);
    submitted_ = processed_ = generated_ = rejected_ = executed_orders_ = 0;
    ++session_;
    ++revision_;
    session_start_ = Clock::now();
    events_.clear();
    latencies_.clear();
    completions_.clear();
    recent_orders_.clear();
}

void MarketSimulator::set_speed(int speed) {
    validate_speed(speed);
    std::lock_guard lock(schedule_mutex_);
    if (speed_ != speed) ++revision_;
    speed_ = speed;
    next_order_ = Clock::now();
    turn_.notify_all();
}

void MarketSimulator::set_workload(int traders, int speed) {
    validate_speed(speed);
    std::lock_guard lock(schedule_mutex_);
    flow_.ensure_streams(traders);
    while (static_cast<int>(traders_.size()) < traders) {
        const int index = static_cast<int>(traders_.size());
        traders_.emplace_back(&MarketSimulator::trade, this, index);
    }
    if (traders != trader_count_ || speed != speed_) ++revision_;
    trader_count_ = traders;
    speed_ = speed;
    next_order_ = Clock::now();
    turn_.notify_all();
}

Execution MarketSimulator::submit_manual(Order order) {
    auto receipt = std::make_shared<std::promise<Execution>>();
    auto result = receipt->get_future();
    {
        std::lock_guard lock(schedule_mutex_);
        if (!incoming_.push(order, receipt)) throw std::runtime_error("queue closed");
        ++submitted_;
    }
    return result.get();
}

Snapshot MarketSimulator::snapshot() {
    Snapshot snap{};
    {
        std::lock_guard schedule(schedule_mutex_);
        std::lock_guard market(market_mutex_);
        snap.running = running_;
        snap.speed = speed_;
        snap.traders = running_ ? trader_count_ : 0;
        snap.orders = processed_;
        snap.trades = engine_->trade_count();
        const auto now = Clock::now();
        const auto cutoff = now - std::chrono::seconds(1);
        snap.rate = completions_.end() - std::upper_bound(completions_.begin(), completions_.end(), cutoff);
        snap.samples_ns.assign(latencies_.begin(), latencies_.end());
        snap.events.assign(events_.begin(), events_.end());
        snap.configured_traders = trader_count_;
        snap.seed = seed_;
        snap.queue_depth = incoming_.depth();
        snap.queue_capacity = incoming_.capacity();
        snap.submitted = submitted_;
        snap.executed_orders = executed_orders_;
        snap.rejected = rejected_;
        snap.session = session_;
        snap.revision = revision_;
        snap.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - session_start_).count();
        for (std::size_t i = 0; i < stocks.size(); ++i) {
            const auto& book = engine_->book(i);
            auto& out = snap.markets[i];
            out.last = book.history().empty() ? stocks[i].opening : book.history().back().price;
            out.bids = book.depth(Side::buy, 10);
            out.asks = book.depth(Side::sell, 10);
            out.trades.assign(book.history().begin(), book.history().end());
        }
    }
    auto latency = summarize(snap.samples_ns);
    snap.average_us = latency.average_us;
    snap.p99_us = latency.p99_us;
    return snap;
}
} // namespace mini
