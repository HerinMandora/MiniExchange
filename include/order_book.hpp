#pragma once

#include "order.hpp"
#include <deque>
#include <list>
#include <map>
#include <unordered_map>
#include <vector>

namespace mini {
class MatchingEngine;
class OrderBook {
public:
    OrderBook() = default;
    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    std::vector<Level> depth(Side side, std::size_t limit) const;
    const std::deque<Trade>& history() const { return trades_; }
private:
    friend class MatchingEngine;
    struct PriceLevel {
        std::list<RestingOrder> orders;
        std::int64_t quantity = 0;
    };
    using Levels = std::map<Price, PriceLevel>;
    struct Location {
        Side side;
        Levels::iterator level;
        std::list<RestingOrder>::iterator order;
    };
    Levels bids_, asks_;
    std::unordered_map<OrderId, Location> locations_;
    std::deque<Trade> trades_;
    Execution match(const Order& order, OrderId id, std::uint64_t& trade_count);
    bool cancel(OrderId id);
};
} // namespace mini
