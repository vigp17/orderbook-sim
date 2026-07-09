"""Quick tour of the pyorderbook bindings.

Build first:
    cmake -B build -DORDERBOOK_BUILD_PYTHON=ON && cmake --build build -j
Then run from the build directory (or add it to PYTHONPATH):
    python3 ../python/example.py
"""

import random
import time

from pyorderbook import OrderBook, Side


def main() -> None:
    book = OrderBook()

    # Build a small book.
    book.add_limit(1, Side.BUY, 99, 10)
    book.add_limit(2, Side.BUY, 100, 5)
    book.add_limit(3, Side.SELL, 101, 8)
    book.add_limit(4, Side.SELL, 102, 12)

    print(f"best bid / ask : {book.best_bid()} / {book.best_ask()}"
          f"   spread: {book.spread()}")

    # An aggressive buy sweeps the ask side.
    trades = book.add_limit(5, Side.BUY, 102, 15)
    print("trades:", trades)
    print("bid depth:", book.depth(Side.BUY, 5))
    print("ask depth:", book.depth(Side.SELL, 5))

    # Throughput sanity check through the Python layer (FFI overhead incl.).
    n = 200_000
    rng = random.Random(7)
    ops = [(rng.choice((Side.BUY, Side.SELL)),
            1_000 + rng.randint(-20, 20),
            rng.randint(1, 50)) for _ in range(n)]
    t0 = time.perf_counter()
    for i, (side, px, qty) in enumerate(ops, start=100):
        book.add_limit(i, side, px, qty)
    dt = time.perf_counter() - t0
    print(f"\n{n:,} orders through Python in {dt:.3f}s "
          f"({n / dt / 1e6:.2f} M ops/s incl. FFI overhead)")
    s = book.stats
    print(f"stats: accepted={s.orders_accepted} trades={s.trade_count} "
          f"volume={s.volume}")


if __name__ == "__main__":
    main()
