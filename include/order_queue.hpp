#pragma once

#include "order.hpp"
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

namespace mini {
struct IncomingOrder {
    Order order;
    std::shared_ptr<std::promise<Execution>> receipt; // Set only for a manual request.
};

class OrderQueue {
public:
    explicit OrderQueue(std::size_t capacity) : capacity_(capacity) {
        if (!capacity) throw std::invalid_argument("queue capacity must be positive");
    }
    bool push(Order order, std::shared_ptr<std::promise<Execution>> receipt = {}) {
        std::unique_lock lock(mutex_);
        space_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_) return false;
        items_.push_back({order, std::move(receipt)});
        lock.unlock();
        ready_.notify_one();
        return true;
    }
    std::optional<IncomingOrder> pop() {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return closed_ || !items_.empty(); });
        if (items_.empty()) return {};
        auto order = std::move(items_.front());
        items_.pop_front();
        lock.unlock();
        space_.notify_one();
        return order;
    }
    std::size_t depth() {
        std::lock_guard lock(mutex_);
        return items_.size();
    }
    std::size_t capacity() const { return capacity_; }
    void close() {
        std::lock_guard lock(mutex_);
        closed_ = true;
        ready_.notify_all();
        space_.notify_all();
    }
private:
    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable ready_, space_;
    std::deque<IncomingOrder> items_;
    bool closed_ = false;
};
} // namespace mini
