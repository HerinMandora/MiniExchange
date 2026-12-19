#pragma once

#include "market_simulator.hpp"
#include <atomic>

namespace mini {
// The caller owns the socket. Each connection carries a single request.
void serve_client(int client, MarketSimulator& simulator);
void serve_local(int port, MarketSimulator& simulator, const std::atomic<bool>& stopping);
} // namespace mini
