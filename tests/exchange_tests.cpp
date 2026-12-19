#include "http_server.hpp"
#include <algorithm>
#include <atomic>
#include <future>
#include <iostream>
#include <map>
#include <sys/socket.h>
#include <unistd.h>

using namespace mini;
using namespace std::chrono_literals;
namespace {
void check(bool ok, const char* expression, int line) {
    if (!ok) throw std::runtime_error(std::string(expression) + " failed on line " + std::to_string(line));
}
#define CHECK(x) check((x), #x, __LINE__)
Order buy(int p, int q) { return {0, Side::buy, Type::limit, p, q}; }
Order sell(int p, int q) { return {0, Side::sell, Type::limit, p, q}; }

void matching() {
    MatchingEngine e;
    auto maker = e.submit(buy(101, 10));
    auto taker = e.submit(sell(100, 10));
    const auto& tape = e.book(0).history();
    CHECK(maker.id != taker.id && maker.resting == 10 && taker.filled == 10);
    CHECK(tape.size() == 1 && tape[0].maker == maker.id && tape[0].taker == taker.id);
    CHECK(tape[0].price == 101 && tape[0].quantity == 10 && tape[0].aggressor == Side::sell);
    CHECK(e.book(0).depth(Side::buy, 1).empty() && e.book(0).depth(Side::sell, 1).empty());
    e.submit(buy(99, 10));
    e.submit({1, Side::sell, Type::limit, 90, 10});
    e.submit(sell(100, 10));
    CHECK(e.trade_count() == 1 && e.order_count() == 5);
}

void priority() {
    for (auto side : {Side::buy, Side::sell}) {
        MatchingEngine e;
        auto add = side == Side::buy ? buy : sell;
        int better = side == Side::buy ? 102 : 98;
        auto worse = e.submit(add(100, 2));
        auto first = e.submit(add(better, 3));
        auto second = e.submit(add(better, 4));
        auto take = side == Side::buy ? sell : buy;
        e.submit(take(100, 2));
        e.submit(take(100, 7));
        const auto& tape = e.book(0).history();
        CHECK(tape.size() == 4 && tape[0].maker == first.id && tape[1].maker == first.id);
        CHECK(tape[1].quantity == 1 && tape[2].maker == second.id && tape[3].maker == worse.id);
        CHECK(tape[2].price == better && tape[3].price == 100);
    }
}

void partial() {
    MatchingEngine e;
    e.submit(sell(100, 8));
    e.submit(sell(100, 3));
    auto result = e.submit(buy(100, 5));
    CHECK(result.filled == 5 && result.resting == 0);
    CHECK(e.book(0).depth(Side::sell, 1)[0].quantity == 6);
    result = e.submit(buy(102, 20));
    CHECK(result.filled == 6 && result.resting == 14 && result.expired == 0);
    CHECK(e.book(0).depth(Side::buy, 1)[0].quantity == 14);
}

void market() {
    MatchingEngine e;
    Order take{0, Side::buy, Type::market, 0, 9};
    CHECK(e.submit(take).expired == 9);
    e.submit(sell(101, 2));
    e.submit(sell(102, 4));
    auto result = e.submit(take);
    CHECK(result.filled == 6 && result.expired == 3 && result.resting == 0);
    CHECK(e.book(0).depth(Side::buy, 1).empty() && e.book(0).depth(Side::sell, 1).empty());
}

void cancellation() {
    MatchingEngine e;
    auto a = e.submit(sell(99, 5));
    auto b = e.submit(sell(99, 7));
    e.submit(buy(99, 2));
    CHECK(!e.cancel(1, a.id));
    CHECK(e.cancel(0, a.id) && !e.cancel(0, a.id));
    CHECK(e.book(0).depth(Side::sell, 1)[0].quantity == 7);
    e.submit(buy(99, 7));
    CHECK(!e.cancel(0, b.id));
    auto bid = e.submit(buy(1, 1));
    CHECK(e.cancel(0, bid.id) && e.book(0).depth(Side::buy, 1).empty());
}

void validation() {
    MatchingEngine e;
    for (Order bad : {buy(0, 1), buy(-1, 1), sell(100, 0), buy(1, -1),
                      Order{3, Side::buy, Type::market, 0, 1},
                      Order{-1, Side::sell, Type::limit, 100, 1},
                      Order{0, Side::sell, Type::market, 101, 1},
                      Order{0, static_cast<Side>(22), Type::limit, 100, 1},
                      Order{0, Side::buy, static_cast<Type>(22), 100, 1}}) {
        try { e.submit(bad); CHECK(false); } catch (const std::invalid_argument&) {}
    }
    CHECK(e.order_count() == 0 && e.trade_count() == 0);
    auto latency = summarize({1000, 2000, 3000, 4000});
    CHECK(latency.average_us == 2.5 && latency.p99_us == 4);
    std::vector<std::int64_t> samples(100, 1000);
    samples.back() = 9000;
    CHECK(summarize(samples).p99_us == 1);
}

void queue() {
    OrderQueue q(1);
    CHECK(q.push(buy(100, 1)));
    auto writer = std::async(std::launch::async, [&] { return q.push(buy(101, 2)); });
    CHECK(writer.wait_for(20ms) == std::future_status::timeout);
    CHECK(q.pop()->order.price == 100 && writer.get());
    auto blocked = std::async(std::launch::async, [&] { return q.push(buy(102, 3)); });
    CHECK(blocked.wait_for(20ms) == std::future_status::timeout);
    q.close();
    CHECK(!blocked.get() && q.pop()->order.price == 101 && !q.pop() && !q.push(buy(100, 1)));

    OrderQueue empty(2);
    auto reader = std::async(std::launch::async, [&] { return empty.pop(); });
    CHECK(reader.wait_for(20ms) == std::future_status::timeout);
    empty.close();
    CHECK(!reader.get());

    OrderQueue shared(3);
    std::vector<std::thread> producers;
    for (int p = 0; p < 4; ++p)
        producers.emplace_back([&, p] {
            for (int i = 0; i < 100; ++i) shared.push(buy(1 + p * 100 + i, 1));
        });
    std::vector<int> seen;
    for (int i = 0; i < 400; ++i) seen.push_back(shared.pop()->order.price);
    for (auto& producer : producers) producer.join();
    std::sort(seen.begin(), seen.end());
    for (int i = 0; i < 400; ++i) CHECK(seen[i] == i + 1);
}

Snapshot await_orders(MarketSimulator& sim, unsigned target) {
    auto deadline = Clock::now() + 3s;
    do {
        auto s = sim.snapshot();
        if (s.orders >= target) return s;
        std::this_thread::sleep_for(2ms);
    } while (Clock::now() < deadline);
    throw std::runtime_error("timed out waiting for orders");
}

void shutdown() {
    for (int i = 0; i < 6; ++i) {
        MarketSimulator s(4, 19, 1000);
        CHECK(!s.snapshot().running);
        s.start();
        CHECK(await_orders(s, 8).traders == 4);
        s.pause();
        auto snap = s.snapshot();
        std::this_thread::sleep_for(6ms);
        CHECK(s.snapshot().orders == snap.orders && !snap.running && !snap.traders);
        s.reset();
        CHECK(s.snapshot().orders == 0 && s.snapshot().trades == 0);
        s.set_speed(1);
        s.start(); // Destroy while workers are waiting on the long pacing interval.
        await_orders(s, 1);
    }
}

void replay() {
    MarketSimulator s(5, 72, 1000);
    for (int run = 0; run < 2; ++run) {
        s.start();
        await_orders(s, 180);
        s.pause();
        const auto snap = s.snapshot();
        MatchingEngine reference;
        seed_books(reference);
        OrderFlow flow(5, 72);
        for (unsigned i = 0; i < snap.orders; ++i) reference.submit(flow.next(i % 5));
        CHECK(snap.trades > 0 && reference.trade_count() == snap.trades);
        for (int i = 0; i < 3; ++i) {
            const auto& expected = reference.book(i).history();
            const auto& actual = snap.markets[i].trades;
            CHECK(actual.size() == expected.size());
            for (std::size_t j = 0; j < actual.size(); ++j) {
                CHECK(actual[j].sequence == expected[j].sequence && actual[j].price == expected[j].price);
                CHECK(actual[j].maker == expected[j].maker && actual[j].taker == expected[j].taker);
                CHECK(actual[j].quantity == expected[j].quantity);
            }
        }
        s.reset();
    }
}

std::string request(MarketSimulator& sim, std::string first, bool control = true) {
    int fd[2];
    CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    std::string raw = first + " HTTP/1.1\r\n" + (control ? "X-MiniExchange: 1\r\n" : "") + "\r\n";
    CHECK(::write(fd[0], raw.data(), raw.size()) == static_cast<ssize_t>(raw.size()));
    auto server = std::jthread([&] { serve_client(fd[1], sim); ::close(fd[1]); });
    std::string reply;
    char buffer[4096];
    ssize_t n;
    while ((n = ::read(fd[0], buffer, sizeof(buffer))) > 0) reply.append(buffer, n);
    ::close(fd[0]);
    CHECK(n == 0);
    return reply;
}

void http() {
    MarketSimulator s(3, 42, 400);
    CHECK(request(s, "GET /").find("id=\"chart\"") != std::string::npos);
    CHECK(request(s, "GET /app.js").find("drawPlot") != std::string::npos);
    CHECK(request(s, "GET /charts.js").find("getContext") != std::string::npos);
    CHECK(request(s, "GET /style.css").find("text/css") != std::string::npos);
    CHECK(request(s, "GET /unknown").starts_with("HTTP/1.1 404"));
    CHECK(request(s, "POST /api/start", false).starts_with("HTTP/1.1 403"));
    CHECK(request(s, "POST /api/start").find("\"running\":true") != std::string::npos);
    CHECK(await_orders(s, 40).trades > 0);
    CHECK(request(s, "POST /api/pause").find("\"running\":false") != std::string::npos);
    CHECK(request(s, "POST /api/speed?value=19").find("\"speed\":19,") != std::string::npos);
    for (auto value : {"0", "1001", "1x", "-2", ""})
        CHECK(request(s, "POST /api/speed?value=" + std::string(value)).starts_with("HTTP/1.1 400"));
    auto reply = request(s, "GET /api/state");
    CHECK(reply.find("\"orders\":" + std::to_string(s.snapshot().orders) + ",") != std::string::npos);
    CHECK(request(s, "POST /api/reset").find("\"orders\":0,\"trades\":0") != std::string::npos);
}
void manual() {
    MarketSimulator sim(2, 42, 1000);
    auto resting = sim.submit_manual(buy(1, 15));
    CHECK(resting.id > 0 && resting.resting == 15 && resting.filled == 0);
    auto fill = sim.submit_manual({0, Side::buy, Type::market, 0, 100000});
    CHECK(fill.filled > 0 && fill.filled + fill.expired == 100000);
    try { sim.submit_manual(sell(1, 0)); CHECK(false); } catch (const std::invalid_argument&) {}
    auto both = sim.submit_manual(sell(1, 100000));
    CHECK(both.filled > 0 && both.resting > 0);
    auto s = sim.snapshot();
    CHECK(!s.running && s.submitted == 4 && s.orders == 4 && s.executed_orders == 2);
    CHECK(s.rejected == 1 && s.events.size() == 4 && s.samples_ns.size() == 4);
    CHECK(s.events[2].manual && s.events[2].rejected && s.events[3].sequence == 4);
    CHECK(s.events[3].result.resting == both.resting && s.queue_depth == 0 && s.queue_capacity == 256);

    sim.start();
    std::vector<std::future<Execution>> receipts;
    for (int i = 0; i < 12; ++i)
        receipts.push_back(std::async(std::launch::async, [&] { return sim.submit_manual(buy(1, 1)); }));
    std::vector<OrderId> ids;
    for (auto& receipt : receipts) ids.push_back(receipt.get().id);
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
    sim.pause();
    CHECK(sim.snapshot().orders == sim.snapshot().submitted);
    sim.reset();
    auto fresh = sim.snapshot();
    CHECK(fresh.session != s.session && !fresh.orders && !fresh.rejected && !fresh.executed_orders);
    CHECK(fresh.events.empty() && fresh.samples_ns.empty());

    for (int i = 0; i < 4100; ++i) sim.submit_manual(buy(1, 1));
    auto full = sim.snapshot();
    CHECK(full.orders == 4100 && full.samples_ns.size() == 4096);
    CHECK(full.events.size() == 32 && full.events.back().sequence == full.orders);
    CHECK(full.events.back().latency_ns == full.samples_ns.back());
}

void workload() {
    MarketSimulator sim(2, 42, 200);
    auto before = sim.snapshot();
    sim.set_workload(5, 1000);
    sim.start();
    auto first = await_orders(sim, 20);
    CHECK(first.traders == 5 && first.speed == 1000 && first.revision > before.revision);
    sim.set_workload(1, 500);
    auto second = await_orders(sim, first.orders + 5);
    CHECK(second.traders == 1 && second.configured_traders == 1);
    sim.reset();
    sim.set_workload(5, 1000); // Parked workers resume with reset random streams.
    sim.start();
    CHECK(await_orders(sim, 50).events.size() == 32);
    sim.pause();
    auto s = sim.snapshot();
    auto summary = summarize(s.samples_ns);
    CHECK(s.orders == s.samples_ns.size() && s.submitted == s.orders);
    CHECK(summary.p99_us == s.p99_us && summary.average_us == s.average_us);
}

void commands() {
    MarketSimulator sim(2, 1, 10);
    std::string order = "POST /api/order?stock=0&side=buy&type=limit&price=10&quantity=2";
    CHECK(request(sim, order, false).starts_with("HTTP/1.1 403"));
    CHECK(request(sim, order).find("\"resting\":2") != std::string::npos);
    CHECK(request(sim, order + "&quantity=5").starts_with("HTTP/1.1 400"));
    CHECK(request(sim, "POST /api/order?stock=0&side=x&type=limit&price=12&quantity=1").starts_with("HTTP/1.1 400"));
    CHECK(request(sim, "POST /api/order?stock=-1&side=sell&type=limit&price=1&quantity=1").starts_with("HTTP/1.1 400"));
    CHECK(sim.snapshot().orders == 2 && sim.snapshot().rejected == 1);
    CHECK(request(sim, "POST /api/workload?speed=50&traders=3").starts_with("HTTP/1.1 200"));
    CHECK(request(sim, "POST /api/workload?traders=33&speed=100").starts_with("HTTP/1.1 400"));
    CHECK(request(sim, "POST /api/workload?traders=1&speed=0").starts_with("HTTP/1.1 400"));
    CHECK(sim.snapshot().configured_traders == 3 && sim.snapshot().speed == 50);
}

}

int main(int argc, char** argv) {
    std::map<std::string, void(*)()> suites{{"matching", matching}, {"priority", priority},
        {"partial", partial}, {"market", market}, {"cancellation", cancellation}, {"validation", validation},
        {"queue", queue}, {"shutdown", shutdown}, {"replay", replay}, {"http", http}, {"manual", manual},
        {"workload", workload}, {"commands", commands}};
    try {
        if (argc != 2) throw std::invalid_argument("expected a suite name");
        suites.at(argv[1])();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
