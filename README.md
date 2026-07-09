# orderbook-sim

A price-time priority **limit order book and matching engine** in C++20, with a
GoogleTest correctness suite, a latency/throughput benchmark harness, and
pybind11 bindings for strategy research in Python.

```
throughput   5.4 M ops/s        latency p50    125 ns
trades/run   ~1 M (2M-op flow)  latency p99    1.4 µs
```
*(Apple M-series, Apple clang,  -O3 — see [Benchmarks](#benchmarks))*

## Why this exists

Matching engines are the core infrastructure of electronic markets, and they
concentrate a set of engineering problems I care about: deterministic
correctness under adversarial input, cache-conscious data structure choice,
and microsecond-scale latency budgets. My background is verification of
safety-critical automotive systems (ISO 26262), and this project applies the
same discipline to exchange semantics: every rule the engine implements is
pinned down by a test.

## Design

Two ordered maps (bids descending, asks ascending) hold FIFO queues of
resting orders per price level, so the best level on either side is always
`begin()`. A hash index `order_id → {side, price, list iterator}` provides
O(1) expected-time cancels — `std::list` iterators are stable under
insertion and erasure elsewhere, which is exactly the property required.

| Operation                     | Complexity (L = populated price levels)   |
|-------------------------------|-------------------------------------------|
| Submit, no cross              | O(log L)                                  |
| Match                         | O(1) per fill + O(log L) per level swept  |
| Cancel                        | O(1) expected (O(log L) if level empties) |
| Best bid / ask / spread       | O(1)                                      |
| L2 depth snapshot (top N)     | O(N)                                      |

Semantics implemented (and tested):

- **Price-time priority** — better price first; FIFO within a level.
- **Trades print at the maker's price** — price improvement goes to the taker.
- **Limit, market, and IOC** order types; market/IOC remainders never rest.
- **Cancel/replace loses time priority** (standard exchange behavior) and
  trades immediately if repriced through the touch.
- **Integer tick prices** — floating-point price comparison makes matching
  non-deterministic; conversion to ticks happens at the system boundary.
- **Deliberately single-threaded** — real matching engines are, because a
  total order over events is the correctness requirement. Concurrency
  belongs at the gateway/network layer, not inside the book.

## Correctness

26 GoogleTest cases organized like an exchange certification suite: resting
and quoting behavior, matching semantics (full/partial fills, multi-level
sweeps, maker-price execution), priority rules, order lifecycle
(cancel/replace/IOC/market edge cases), input validation, and a
**200,000-operation randomized fuzz test** that asserts the core invariant
after every single operation: *the book is never crossed*
(best bid < best ask). A crossed book means the engine failed to match
marketable orders — the canonical order book bug.

```
[==========] 26 tests from 7 test suites ran. (68 ms total)
[  PASSED  ] 26 tests.
```

## Benchmarks

Synthetic flow of 2M operations: 55% passive limits placed relative to the
*live* mid (so flow tracks the book as it drifts), 15% aggressive limits
through the touch, 10% market orders, 20% cancels of random live orders.
All randomness is pre-generated outside the timed loop, so the benchmark
measures the engine — not the RNG.

| Metric              | Apple M-series (clang) | 1 vCPU container (gcc 13) |
|---------------------|------------------------|---------------------------|
| Throughput          | **5.42 M ops/s**       | 2.62 M ops/s              |
| Latency p50         | 125 ns                 | 247 ns                    |
| Latency p90         | 541 ns                 | 722 ns                    |
| Latency p99         | 1.38 µs                | 1.55 µs                   |
| Latency p99.9       | 2.0 µs                 | 4.3 µs                    |
| Trades generated    | ~988k                  | ~989k                     |

```bash
./build/orderbook_bench 2000000
```

## Build & run

Requires CMake ≥ 3.16 and a C++20 compiler (clang on macOS, gcc on Linux).
GoogleTest and pybind11 are fetched automatically.

```bash
cmake -B build -DORDERBOOK_BUILD_PYTHON=ON
cmake --build build -j
ctest --test-dir build          # run the test suite
./build/orderbook_bench         # run the benchmark
```

## Python bindings

```python
from pyorderbook import OrderBook, Side

book = OrderBook()
book.add_limit(1, Side.SELL, 101, 8)
trades = book.add_limit(2, Side.BUY, 102, 15)   # crosses -> fills at 101
print(trades)               # [Trade(maker=1, taker=2, price=101, qty=8)]
print(book.depth(Side.BUY, 5))
```

~0.95 M ops/s sustained through the Python layer (FFI overhead included) —
fast enough to drive market-microstructure simulations from a notebook.
See `python/example.py`.

## Roadmap

- **v2 optimized book**: pooled allocation + intrusive lists + flat
  price-level array, benchmarked head-to-head against this implementation.
- **ITCH 5.0 replay**: reconstruct a real NASDAQ book from historical
  message data and validate against published BBO.
- **Queue-position simulator**: estimate fill probability for passive
  orders — the input a market-making strategy actually needs.
- **Integration with `quant-engine`**: use the book as the execution layer
  of an event-driven backtester.

## License

MIT
