#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace mini {
using OrderId = std::uint64_t;
using Price = int; // One tick is one cent.
enum class Side { buy, sell };
enum class Type { limit, market };
struct Stock {
    std::string_view symbol, name;
    Price opening;
};
inline constexpr std::array<Stock, 3> stocks{{
    {"ARD", "Arden Systems", 12400},
    {"NVL", "Novella Energy", 6850},
    {"KST", "Kestrel Materials", 9320}
}};

struct Order {
    int stock;
    Side side;
    Type type;
    Price price; // Market orders use zero.
    int quantity;
};
struct RestingOrder {
    OrderId id;
    int remaining;
};
struct Trade {
    std::uint64_t sequence;
    OrderId maker, taker;
    Price price;
    int quantity;
    Side aggressor;
};
struct Level {
    Price price;
    std::int64_t quantity;
};
struct Execution {
    OrderId id;
    int filled, resting, expired;
};
} // namespace mini
