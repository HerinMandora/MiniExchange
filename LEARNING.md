# Reading MiniExchange

Start with `include/order.hpp` for the units and message types. Read `src/order_book.cpp` alongside the `priority` and `partial` cases in `tests/exchange_tests.cpp`. Then follow an order from `MarketSimulator::trade` through `OrderQueue` to `MarketSimulator::match`.

## Follow a fill

Suppose two sellers offer 5 and 8 shares at 10,000 ticks, in that order. A buy limit for 9 shares at 10,002 takes all 5 from the first seller and 4 from the second. Both trades execute at the resting price of 10,000 ticks ($100.00). The second seller keeps its position with 4 shares remaining. Each fill has its own trade ID, and both refer to the same incoming order ID.

The engine validates each order and assigns a session-wide ID. A book checks the best opposing price until it fills the order, reaches the limit price, or runs out of liquidity. An unfilled limit can join its own side. A market order returns any unfilled quantity as expired.

## Read the book containers

Each side is an ascending `std::map` keyed by price. The lowest ask is at the beginning and the highest bid is at the end. Inside a price level, a `std::list` keeps arrival order and gives each resting order a stable iterator. A hash map maps an order ID to its side, level, and list position, so cancellation can erase the correct remainder without scanning the queue. Each level also tracks total quantity for depth snapshots.

## Trace a thread handoff

Each trader owns a random stream. A condition variable assigns generation turns in round-robin order and supplies the pacing delay. The scheduling mutex covers generation and enqueueing, which preserves the order sequence across runs. The matcher can consume independently.

Each queue entry carries an order and an optional promise. A manual HTTP request waits on the corresponding future after releasing the scheduling mutex. Only the matching thread fills the promise with an execution receipt or a validation exception. Growing the workload starts additional producer threads when needed. Reducing it parks excess threads on the scheduling condition variable.

The bounded queue has separate conditions for data and free space. Waiting releases the queue mutex. Closing wakes both groups, rejects further submissions, and lets the consumer drain accepted orders. The simulator destructor joins every worker. Pause waits until processed and submitted counts agree, which makes a paused snapshot a stable point to inspect.

## Trace a dashboard update

`src/http_server.cpp` handles `GET /api/state`. The simulator briefly locks scheduling and market state, copies visible depth, trades, counters, and latency samples, then releases both locks. Percentile calculation and JSON formatting use the copy. In `dashboard/app.js`, selecting a symbol redraws the canvas, quotes, and tape from that same snapshot. The horizontal chart axis is execution sequence. Controls send a POST and render the returned state.

## Read the measurements

The matcher reads the steady clock immediately before and after submission. At most 4,096 live samples contribute to the mean and nearest-rank P99. For 100 sorted samples, P99 is sample 99. The code uses `std::nth_element` on a copy to find that rank. The one-second throughput count ages out even when the simulation pauses.

For a workload capture, the browser remembers the initial completion count and the engine’s steady-clock timestamp. Each subsequent snapshot contributes just the new entries from its latency window. This avoids double-counting overlapping snapshots and mixing in completions from before the capture.

The benchmark in `src/main.cpp` times the same operation on pre-generated inputs. It isolates engine costs. To study user-visible latency, add a separate timestamp at queue insertion and compare it with completion under different loads.

## Small exercises

- Add a test that cancels the middle of three orders at one price and checks the surviving fill order.
- Compute volume-weighted average execution price for the selected stock’s visible trade history. Weight each price by filled quantity.
- Compare benchmark results for several seeds. Record the trade count alongside throughput so that you can see how the workload differs.
