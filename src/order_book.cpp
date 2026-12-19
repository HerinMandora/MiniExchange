#include "order_book.hpp"
#include <algorithm>
#include <iterator>

namespace mini {
Execution OrderBook::match(const Order& order, OrderId id, std::uint64_t& trade_count) {
    const bool buying = order.side == Side::buy;
    auto& opposite = buying ? asks_ : bids_;
    int remaining = order.quantity;
    while (remaining > 0 && !opposite.empty()) {
        auto best = buying ? opposite.begin() : std::prev(opposite.end());
        const Price price = best->first;
        if (order.type == Type::limit && (buying ? price > order.price : price < order.price))
            break;

        auto& level = best->second;
        auto& maker = level.orders.front();
        const int quantity = std::min(remaining, maker.remaining);
        trades_.push_back({++trade_count, maker.id, id, price, quantity, order.side});
        if (trades_.size() > 256) trades_.pop_front();
        remaining -= quantity;
        level.quantity -= quantity;
        maker.remaining -= quantity;
        if (maker.remaining == 0) {
            locations_.erase(maker.id);
            level.orders.pop_front();
            if (level.orders.empty()) opposite.erase(best);
        }
    }
    if (remaining && order.type == Type::limit) {
        auto& own = buying ? bids_ : asks_;
        auto level = own.try_emplace(order.price).first;
        auto& queue = level->second.orders;
        queue.push_back({id, remaining});
        level->second.quantity += remaining;
        locations_.emplace(id, Location{order.side, level, std::prev(queue.end())});
        return {id, order.quantity - remaining, remaining, 0};
    }
    return {id, order.quantity - remaining, 0, remaining};
}

bool OrderBook::cancel(OrderId id) {
    auto found = locations_.find(id);
    if (found == locations_.end()) return false;
    auto [side, level, order] = found->second;
    level->second.quantity -= order->remaining;
    level->second.orders.erase(order);
    if (level->second.orders.empty())
        (side == Side::buy ? bids_ : asks_).erase(level);
    locations_.erase(found);
    return true;
}

std::vector<Level> OrderBook::depth(Side side, std::size_t limit) const {
    std::vector<Level> result;
    if (side == Side::buy) {
        for (auto it = bids_.rbegin(); it != bids_.rend() && result.size() < limit; ++it)
            result.push_back({it->first, it->second.quantity});
    } else {
        for (const auto& [price, level] : asks_) {
            if (result.size() >= limit) break;
            result.push_back({price, level.quantity});
        }
    }
    return result;
}
} // namespace mini
