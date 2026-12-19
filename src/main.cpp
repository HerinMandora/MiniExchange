#include "http_server.hpp"
#include <charconv>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <limits>

using namespace mini;
namespace {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> stopping{false};
void on_signal(int) { stopping.store(true, std::memory_order_relaxed); }

unsigned number(std::string_view input, unsigned low, unsigned high, std::string_view option) {
    unsigned value = 0;
    auto end = input.data() + input.size();
    auto [ptr, ec] = std::from_chars(input.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < low || value > high)
        throw std::invalid_argument(std::string(option) + " expects " + std::to_string(low) +
                                    ".." + std::to_string(high));
    return value;
}

void benchmark(unsigned count, int traders, unsigned seed) {
    MatchingEngine engine;
    seed_books(engine);
    OrderFlow flow(traders, seed);
    std::vector<Order> orders;
    orders.reserve(count);
    for (unsigned i = 0; i < count; ++i) orders.push_back(flow.next(i % traders));
    std::vector<std::int64_t> samples;
    samples.reserve(count);
    auto begin = Clock::now();
    for (const Order& order : orders) {
        auto start = Clock::now();
        engine.submit(order);
        auto end = Clock::now();
        samples.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
    }
    const auto seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    const auto latency = summarize(std::move(samples));
    std::cout << std::fixed << std::setprecision(3)
              << "Orders: " << count << "\nTrades: " << engine.trade_count()
              << "\nElapsed (s): " << seconds << "\nOrders/s: " << std::setprecision(0) << count / seconds
              << std::setprecision(3) << "\nAverage (us): " << latency.average_us
              << "\nP99 (us): " << latency.p99_us << '\n';
}
}

int main(int argc, char** argv) {
    try {
        unsigned count = 0, traders = 6, speed = 45, seed = 42, port = 8080;
        for (int i = 1; i < argc; ++i) {
            std::string_view option = argv[i];
            if (option == "--help") {
                std::cout << "miniexchange [--port 1..65535] [--traders 1..32] [--speed 1..1000]"
                             " [--seed UINT32] [--benchmark 1..5000000]\n";
                return 0;
            }
            if (i + 1 >= argc) throw std::invalid_argument("missing value for " + std::string(option));
            std::string_view value = argv[++i];
            if (option == "--port") port = number(value, 1, 65535, option);
            else if (option == "--traders") traders = number(value, 1, 32, option);
            else if (option == "--speed") speed = number(value, 1, 1000, option);
            else if (option == "--seed") seed = number(value, 0, std::numeric_limits<unsigned>::max(), option);
            else if (option == "--benchmark") count = number(value, 1, 5'000'000, option);
            else throw std::invalid_argument("unknown option " + std::string(option));
        }
        if (count) benchmark(count, traders, seed);
        else {
            std::signal(SIGPIPE, SIG_IGN);
            std::signal(SIGINT, on_signal);
            std::signal(SIGTERM, on_signal);
            MarketSimulator simulator(traders, seed, speed);
            simulator.start();
            serve_local(port, simulator, stopping);
        }
    } catch (const std::exception& e) {
        std::cerr << "miniexchange: " << e.what() << '\n';
        return 1;
    }
}
