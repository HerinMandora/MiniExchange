# MiniExchange

A C++20 electronic exchange simulator for exploring order matching, concurrency and performance measurement. Three fictional stocks trade in a synthetic market; the browser dashboard displays live order books, fills and engine telemetry.

**Stack:** C++20 · Linux · CMake · STL · POSIX sockets · HTML · CSS · JavaScript

## Highlights

- Price-time priority with market and limit orders, full and partial fills, and cancellation support.
- Bounded, thread-safe FIFO feeding a single matching thread.
- Reproducible seeded order flow and configurable workloads (1–32 traders, 1–1,000 aggregate target orders/s).
- Live throughput, mean and P99 processing latency, latency distribution and workload captures.
- Isolated matching benchmark and 13 automated test suites.

## Dashboard

### Market Terminal

Inspect execution prices, market depth and recent trades; submit manual orders to the same matching engine used by simulated traders.

![Market Terminal](docs/screenshots/market-terminal.webp)

### Exchange Engine

Trace the order-processing path, queue occupancy, trade counts, and live performance.

![Exchange Engine](docs/screenshots/exchange-engine.webp)

### Performance Lab

Compare actual versus target throughput, examine latency distributions, and capture workload results.

![Performance Lab](docs/screenshots/performance-lab.webp)

## Build and run

Requirements: Linux, a C++20 compiler (GCC or Clang), CMake 3.16+, and a web browser. On Ubuntu, install the build tools with `sudo apt install build-essential cmake`. Then run:

```sh
git clone https://github.com/HerinMandora/MiniExchange.git
cd MiniExchange
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/miniexchange --traders 6 --speed 45 --seed 42 --port 8080
```

Open [the local dashboard](http://127.0.0.1:8080/). The simulation starts on launch. Press Ctrl+C in the terminal to stop it.

- **Market Terminal** shows executions, the spread, ten price levels per side, and cumulative visible depth. Hover over a chart or focus it and use the arrow keys to inspect values. Submit a market or limit order for the selected stock to receive its engine-assigned ID and filled, resting, and expired share counts.
- **Exchange Engine** shows the active producers, sampled queue occupancy, single matcher, books, and fills. Select a stage to inspect its role. The event log identifies manual and trader submissions. An order with fills counts once even if it generates multiple trades. Rejected orders count engine validation failures. Malformed HTTP commands stop before the queue.
- **Performance Lab** changes the active workload between 1–32 traders and 1–1,000 target orders/s. The distribution uses the latest 4,096 submission timings. During a capture the browser collects every newly completed submission, including manual orders, and divides completions by elapsed engine time. It computes the mean and nearest-rank P99 from those same samples. The requested capture duration ends at the first snapshot after that interval. A reset, workload change, pause, or gap exceeding the sample buffer interrupts the capture.

Pause drains accepted orders and suspends the traders. The matching thread still accepts manual orders. Reset restores the opening books, clears engine counters and history, rewinds the random streams, and leaves trading paused with the current workload. Each symbol shows its opening price until its first trade.

| Option | Default | Meaning |
| --- | ---: | --- |
| `--traders` | 6 | 1–32 simulated trader threads |
| `--speed` | 45 | Target orders/s across all traders, 1–1,000 |
| `--seed` | 42 | Unsigned 32-bit seed |
| `--port` | 8080 | IPv4 loopback port, 1–65,535 |
| `--benchmark N` | off | Run 1–5,000,000 orders headlessly and exit |

## Architecture

```text
Seeded trader threads      Manual orders (HTTP)
            |                       |
            +----> bounded FIFO <----+
                         |
                 Single matching thread
                         |
          Three price-time-priority order books
                         |
                Trades + engine metrics
                         |
                 JSON snapshot / dashboard
```

Each trader has a seeded random stream. Traders generate orders in seeded round-robin order around a slowly changing reference price; generation and enqueueing are serialized for reproducibility, while the matcher consumes independently. A 256-entry FIFO blocks a producer when full. One matching thread consumes the queue and updates the books. Prices use integer cents. The best price wins, then the oldest order at that price. Limit remainders rest, market remainders expire, and a resting order can be cancelled by stock and ID.

The HTTP thread copies a consistent snapshot under a mutex and serves it as JSON. The dashboard polls twice per second while connected. The matcher can continue processing while the server serializes the snapshot or the browser draws the chart.

### Data structures

| Component | Implementation |
| --- | --- |
| Price levels | `std::map` ordered by integer price ticks |
| Orders at each price | `std::list` in FIFO arrival order |
| Cancellation | `std::unordered_map` from order ID to its resting location |
| Incoming order queue | Bounded `std::deque`, mutex and condition variables |
| Manual order receipt | `std::promise` / `std::future` |

## Benchmark

```sh
./build/miniexchange --benchmark 1000000 --traders 6 --seed 42
```

Recorded local laptop results: three consecutive runs on Ubuntu 26.04.1 x86-64, AMD Ryzen 7 7445HS, GCC 15.2.0, CMake Release. Each run processed 1,000,000 orders and produced 933,907 trades.

| Run | Elapsed (s) | Orders/s | Mean latency (µs) | P99 (µs) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 0.114 | 8,803,874 | 0.091 | 0.271 |
| 2 | 0.121 | 8,280,233 | 0.098 | 0.341 |
| 3 | 0.113 | 8,816,453 | 0.091 | 0.281 |

The benchmark pre-generates orders from six trader streams, then submits them directly to one engine. Throughput covers the submission loop, clock reads, and latency sample collection. Order generation, opening liquidity, the threaded queue, quote expiry after submission, and HTTP are outside that loop.

An additional independent GCC 14.2 optimized build reproduced 1,000,000 submissions and 933,907 trades at 4,635,704 orders/s (mean 0.173 µs, P99 0.410 µs) in a separate execution environment. Timing depends on hardware, compiler and workload.

Both modes use `steady_clock` around `MatchingEngine::submit`. This includes validation, ID assignment, matching, book updates, and trade recording. Queue wait, mutex acquisition, snapshot creation, and browser delivery are outside the latency interval. The benchmark summarizes every sample. The dashboard summarizes its latest 4,096 samples and counts completions in the trailing second.

## Tests and limits

The 13 CTest cases cover matching on both sides, FIFO priority, partial fills, insufficient liquidity, cancellation, invalid orders, queue blocking and closure, worker shutdown, seeded replay, concurrent manual receipts, workload resizing, measurement consistency, and HTTP controls. All 13 passed in Release, with AddressSanitizer and UndefinedBehaviorSanitizer together, and separately with ThreadSanitizer. A separate fresh GCC 14.2 build also passed all 13 test suites. The original sanitizer results are recorded from the earlier test environment, which prevented LeakSanitizer’s exit-time scan. A headless Firefox check exercised all three tabs, manual order entry, chart inspection, workload changes, and capture comparisons with real engine responses through a socket-pair adapter. The original environment blocked direct TCP testing; a subsequent local smoke test received HTTP 200 responses from both the dashboard and the live state endpoint.

- State lives in memory. Each stock retains its latest 256 trades. Queued order remainders expire after 4,096 newer accepted orders. The 48 opening orders are excluded from dashboard order counts.
- The browser keeps up to two minutes of polled chart history and the latest 12 completed captures in memory. Refreshing the page clears these records. The isolated benchmark table reproduces the recorded laptop runs in the Benchmark section.
- For replay, use the same build, seed, trader count, number of orders, and sequence of manual submissions and workload changes. Wall-clock sampling, operating-system scheduling, and measured latency vary between runs.
- This is a simplified continuous market with synthetic flow. It omits balances, fees, auctions, and persistence. The HTTP server handles one local client connection at a time. Keep the source dashboard directory in place when running the built binary.

For a guided walk through the implementation, see [LEARNING.md](LEARNING.md).
