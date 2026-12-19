#pragma once

#include "order_book.hpp"

namespace mini {
class MatchingEngine {
public:
    Execution submit(const Order& order);
    bool cancel(int stock, OrderId id);
    const OrderBook& book(int stock) const { return books_.at(stock); }
    std::uint64_t order_count() const { return orders_; }
    std::uint64_t trade_count() const { return trades_; }
private:
    std::array<OrderBook, stocks.size()> books_;
    std::uint64_t orders_ = 0, trades_ = 0;
};
} // namespace mini
