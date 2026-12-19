#include "matching_engine.hpp"
#include <stdexcept>

namespace mini {
Execution MatchingEngine::submit(const Order& order) {
    if (order.stock < 0 || order.stock >= static_cast<int>(stocks.size()) ||
        (order.side != Side::buy && order.side != Side::sell) ||
        (order.type != Type::market && order.type != Type::limit) ||
        order.quantity <= 0 ||
        (order.type == Type::market ? order.price != 0 : order.price <= 0))
        throw std::invalid_argument("invalid order fields");
    return books_[order.stock].match(order, ++orders_, trades_);
}

bool MatchingEngine::cancel(int stock, OrderId id) {
    return books_.at(stock).cancel(id);
}
} // namespace mini
