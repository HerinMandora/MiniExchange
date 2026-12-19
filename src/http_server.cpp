#include "http_server.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <charconv>
#include <cctype>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <poll.h>
#include <sstream>
#include <system_error>
#include <unistd.h>

namespace mini {
namespace {
struct Socket {
    int fd;
    ~Socket() { if (fd >= 0) ::close(fd); }
};
void socket_error(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}
bool wait_for_socket(int fd, short events, Clock::time_point deadline) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    if (ms <= 0) return false;
    pollfd ready{fd, events, 0};
    return ::poll(&ready, 1, static_cast<int>(ms)) > 0;
}
void levels_json(std::ostream& out, const std::vector<Level>& levels) {
    out << '[';
    for (std::size_t i = 0; i < levels.size(); ++i) {
        if (i) out << ',';
        out << '[' << levels[i].price << ',' << levels[i].quantity << ']';
    }
    out << ']';
}

void execution_json(std::ostream& out, const Execution& e) {
    out << R"({"id":)" << e.id << R"(,"filled":)" << e.filled
        << R"(,"resting":)" << e.resting << R"(,"expired":)" << e.expired << '}';
}

std::string state_json(const Snapshot& s) {
    std::ostringstream out;
    out << std::boolalpha << R"({"running":)" << s.running << R"(,"speed":)" << s.speed
        << R"(,"traders":)" << s.traders << R"(,"orders":)" << s.orders
        << R"(,"trades":)" << s.trades << R"(,"rate":)" << s.rate
        << R"(,"avgUs":)" << s.average_us << R"(,"p99Us":)" << s.p99_us
        << R"(,"submitted":)" << s.submitted << R"(,"rejected":)" << s.rejected
        << R"(,"executedOrders":)" << s.executed_orders << R"(,"queueDepth":)" << s.queue_depth
        << R"(,"queueCapacity":)" << s.queue_capacity << R"(,"configuredTraders":)" << s.configured_traders
        << R"(,"seed":)" << s.seed << R"(,"session":)" << s.session << R"(,"revision":)" << s.revision
        << R"(,"elapsedMs":)" << s.elapsed_ms << R"(,"samplesNs":[)";
    for (std::size_t i = 0; i < s.samples_ns.size(); ++i) {
        if (i) out << ',';
        out << s.samples_ns[i];
    }
    out << R"(],"events":[)";
    for (std::size_t i = 0; i < s.events.size(); ++i) {
        const auto& e = s.events[i];
        if (i) out << ',';
        out << R"({"seq":)" << e.sequence << R"(,"stock":)" << e.order.stock
            << R"(,"side":")" << (e.order.side == Side::buy ? "buy" : "sell")
            << R"(","type":")" << (e.order.type == Type::limit ? "limit" : "market")
            << R"(","qty":)" << e.order.quantity << R"(,"manual":)" << e.manual
            << R"(,"rejected":)" << e.rejected << R"(,"latencyNs":)" << e.latency_ns << R"(,"result":)";
        execution_json(out, e.result);
        out << '}';
    }
    out << R"(],"stocks":[)";
    for (std::size_t i = 0; i < stocks.size(); ++i) {
        const auto& m = s.markets[i];
        if (i) out << ',';
        out << R"({"symbol":")" << stocks[i].symbol << R"(","name":")" << stocks[i].name
            << R"(","open":)" << stocks[i].opening << R"(,"last":)" << m.last << R"(,"bids":)";
        levels_json(out, m.bids);
        out << R"(,"asks":)";
        levels_json(out, m.asks);
        out << R"(,"trades":[)";
        for (std::size_t j = 0; j < m.trades.size(); ++j) {
            const auto& t = m.trades[j];
            if (j) out << ',';
            out << R"({"id":)" << t.sequence << R"(,"price":)" << t.price
                << R"(,"qty":)" << t.quantity << R"(,"side":")"
                << (t.aggressor == Side::buy ? "buy" : "sell") << R"("})";
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}
struct Response {
    std::string status, type, body;
};
using Fields = std::map<std::string_view, std::string_view>;
Fields query_fields(std::string_view query) {
    Fields fields;
    while (!query.empty()) {
        auto end = query.find('&');
        auto pair = query.substr(0, end);
        auto split = pair.find('=');
        if (split == std::string_view::npos || !fields.emplace(pair.substr(0, split), pair.substr(split + 1)).second)
            throw std::invalid_argument("Invalid or duplicate field");
        if (end == std::string_view::npos) break;
        query.remove_prefix(end + 1);
    }
    return fields;
}

int integer(std::string_view value) {
    int result = 0;
    auto end = value.data() + value.size();
    auto [ptr, ec] = std::from_chars(value.data(), end, result);
    if (ec != std::errc{} || ptr != end) throw std::invalid_argument("Expected a whole number");
    return result;
}

Response order_command(const Fields& fields, MarketSimulator& sim) {
    if (fields.size() != 5) throw std::invalid_argument("Expected stock, side, type, price and quantity");
    auto side = fields.at("side"), type = fields.at("type");
    if ((side != "buy" && side != "sell") || (type != "limit" && type != "market"))
        throw std::invalid_argument("Invalid order side or type");
    Order order{integer(fields.at("stock")), side == "buy" ? Side::buy : Side::sell,
                type == "limit" ? Type::limit : Type::market,
                integer(fields.at("price")), integer(fields.at("quantity"))};
    std::ostringstream out;
    execution_json(out, sim.submit_manual(order));
    return {"200 OK", "application/json", out.str()};
}

Response route(const std::string& headers, MarketSimulator& sim) {
    std::istringstream input(headers);
    std::string line, method, path, version, extra;
    std::getline(input, line);
    std::istringstream first(line);
    if (!(first >> method >> path >> version) || (first >> extra) ||
        (version != "HTTP/1.1" && version != "HTTP/1.0"))
        return {"400 Bad Request", "text/plain", "Malformed request"};
    if (method == "GET") {
        if (path == "/api/state") return {"200 OK", "application/json", state_json(sim.snapshot())};
        if (path == "/") path = "/index.html";
        if (path == "/index.html" || path == "/style.css" || path == "/app.js" || path == "/charts.js") {
            std::ifstream file(std::string(DASHBOARD_DIR) + path, std::ios::binary);
            if (!file) return {"500 Internal Server Error", "text/plain", "Missing dashboard asset"};
            auto type = path.ends_with(".js") ? "text/javascript" : path == "/style.css" ? "text/css" : "text/html";
            return {"200 OK", type, {std::istreambuf_iterator<char>(file), {}}};
        }
    } else if (method == "POST") {
        bool control = false;
        while (std::getline(input, line) && line != "\r") {
            for (char& c : line) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (line == "x-miniexchange: 1\r") control = true;
        }
        if (!control) return {"403 Forbidden", "text/plain", "Missing control header"};
        if (path == "/api/start") sim.start();
        else if (path == "/api/pause") sim.pause();
        else if (path == "/api/reset") sim.reset();
        else if (path.starts_with("/api/order?") || path.starts_with("/api/workload?")) {
            try {
                auto fields = query_fields(std::string_view(path).substr(path.find('?') + 1));
                if (path.starts_with("/api/order?")) return order_command(fields, sim);
                if (fields.size() != 2) throw std::invalid_argument("Expected traders and speed");
                sim.set_workload(integer(fields.at("traders")), integer(fields.at("speed")));
            } catch (const std::out_of_range&) {
                return {"400 Bad Request", "text/plain", "Missing field"};
            } catch (const std::invalid_argument& e) {
                return {"400 Bad Request", "text/plain", e.what()};
            } catch (const std::system_error&) {
                return {"503 Service Unavailable", "text/plain", "Worker threads unavailable"};
            }
        } else if (path.starts_with("/api/speed?value=")) {
            auto value = std::string_view(path).substr(sizeof("/api/speed?value=") - 1);
            int speed = 0;
            auto end = value.data() + value.size();
            auto [ptr, ec] = std::from_chars(value.data(), end, speed);
            if (ec != std::errc{} || ptr != end || speed < 1 || speed > 1000)
                return {"400 Bad Request", "text/plain", "Speed must be 1..1000"};
            sim.set_speed(speed);
        } else return {"404 Not Found", "text/plain", "Unknown control"};
        return {"200 OK", "application/json", state_json(sim.snapshot())};
    } else return {"405 Method Not Allowed", "text/plain", "Unsupported method"};
    return {"404 Not Found", "text/plain", "Unknown resource"};
}
}

void serve_client(int client, MarketSimulator& simulator) {
    const int flags = ::fcntl(client, F_GETFL);
    if (flags < 0 || ::fcntl(client, F_SETFL, flags | O_NONBLOCK) < 0) return;
    std::string headers;
    constexpr std::size_t max_header = 8192;
    auto deadline = Clock::now() + std::chrono::seconds(2);
    while (headers.find("\r\n\r\n") == std::string::npos) {
        if (headers.size() >= max_header || !wait_for_socket(client, POLLIN, deadline)) return;
        char buffer[2048];
        auto count = ::read(client, buffer, std::min(sizeof(buffer), max_header - headers.size()));
        if (count <= 0) return;
        headers.append(buffer, count);
    }
    const auto reply = route(headers, simulator);
    std::ostringstream head;
    head << "HTTP/1.1 " << reply.status << "\r\nContent-Type: " << reply.type
         << "\r\nContent-Length: " << reply.body.size()
         << "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n";
    auto data = head.str() + reply.body;
    deadline = Clock::now() + std::chrono::seconds(2);
    std::size_t sent = 0;
    while (sent < data.size()) {
        if (!wait_for_socket(client, POLLOUT, deadline)) return;
        auto count = ::write(client, data.data() + sent, data.size() - sent);
        if (count <= 0) return;
        sent += count;
    }
}

void serve_local(int port, MarketSimulator& simulator, const std::atomic<bool>& stopping) {
    Socket listener{::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)};
    if (listener.fd < 0) socket_error("create localhost socket");
    int reuse = 1;
    if (::setsockopt(listener.fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0)
        socket_error("set reuse address");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::bind(listener.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) socket_error("bind");
    if (::listen(listener.fd, 16) < 0) socket_error("listen");
    std::cout << "Dashboard at http://127.0.0.1:" << port << "/ (Ctrl+C to stop)\n" << std::flush;
    while (!stopping.load(std::memory_order_relaxed)) {
        pollfd ready{listener.fd, POLLIN, 0};
        auto result = ::poll(&ready, 1, 200);
        if (result < 0 && errno != EINTR) socket_error("poll");
        if (result <= 0) continue;
        Socket client{::accept(listener.fd, nullptr, nullptr)};
        if (client.fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            socket_error("accept");
        }
        serve_client(client.fd, simulator);
    }
}
} // namespace mini
