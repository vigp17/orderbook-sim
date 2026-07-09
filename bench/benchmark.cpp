// Throughput / latency benchmark for the matching engine.
//
// Methodology
// -----------
// * The book is seeded with resting liquidity on both sides.
// * A synthetic flow of N operations is generated: passive limits placed
//   relative to the *live* mid (so the flow tracks the book as it drifts),
//   aggressive limits that cross the spread, market orders, and cancels of
//   random live orders. All randomness is pre-generated outside the timed
//   loop so we measure the engine, not the RNG.
// * Throughput is wall-clock over the whole run. Latency is sampled every
//   64th operation with steady_clock and reported as percentiles.
//
// Run:  ./orderbook_bench [num_ops]   (default 2,000,000)

#include "orderbook/order_book.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

using namespace ob;
using Clock = std::chrono::steady_clock;

namespace {

enum class OpType : std::uint8_t { PassiveLimit, AggressiveLimit, Market, Cancel };

struct Op {
    OpType   type;
    Side     side;
    Price    offset;   // ticks away from live mid (passive) or through it (aggressive)
    Quantity qty;
    double   pick;     // in [0,1): index fraction for cancel target selection
};

double percentile(std::vector<double>& v, double p) {
    if (v.empty()) return 0.0;
    const auto k = static_cast<std::size_t>(p * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

}  // namespace

int main(int argc, char** argv) {
    const std::size_t num_ops = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2'000'000;

    // ---- pre-generate flow ------------------------------------------------
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int>       mix(0, 99);
    std::uniform_int_distribution<int>       side_dist(0, 1);
    std::geometric_distribution<Price>       offset_dist(0.25);  // most flow near touch
    std::uniform_int_distribution<Quantity>  qty_dist(1, 100);
    std::uniform_real_distribution<double>   pick_dist(0.0, 1.0);

    std::vector<Op> ops;
    ops.reserve(num_ops);
    for (std::size_t i = 0; i < num_ops; ++i) {
        const int m = mix(rng);
        Op op{};
        op.side = side_dist(rng) == 0 ? Side::Buy : Side::Sell;
        op.qty  = qty_dist(rng);
        op.pick = pick_dist(rng);
        op.offset = 1 + offset_dist(rng);
        if (m < 55)      op.type = OpType::PassiveLimit;
        else if (m < 70) op.type = OpType::AggressiveLimit;
        else if (m < 80) op.type = OpType::Market;
        else             op.type = OpType::Cancel;
        ops.push_back(op);
    }

    // ---- seed the book ----------------------------------------------------
    OrderBook book;
    OrderId next_id = 1;
    std::vector<OrderId> live;
    live.reserve(num_ops / 2);
    constexpr Price kInitialMid = 10'000;
    for (int i = 0; i < 5'000; ++i) {
        const Price off = 1 + offset_dist(rng);
        book.add_limit(next_id, Side::Buy, kInitialMid - off, qty_dist(rng));
        live.push_back(next_id++);
        book.add_limit(next_id, Side::Sell, kInitialMid + off, qty_dist(rng));
        live.push_back(next_id++);
    }

    // ---- timed loop --------------------------------------------------------
    std::vector<double> lat_ns;
    lat_ns.reserve(num_ops / 64 + 1);

    const auto t0 = Clock::now();
    for (std::size_t i = 0; i < ops.size(); ++i) {
        const Op& op = ops[i];
        const bool sampled = (i & 63u) == 0;
        const auto s0 = sampled ? Clock::now() : Clock::time_point{};

        const Price bb = book.best_bid().value_or(kInitialMid - 5);
        const Price ba = book.best_ask().value_or(kInitialMid + 5);
        const Price mid = (bb + ba) / 2;

        switch (op.type) {
            case OpType::PassiveLimit: {
                const Price px = op.side == Side::Buy ? mid - op.offset : mid + op.offset;
                book.add_limit(next_id, op.side, px, op.qty);
                live.push_back(next_id++);
                break;
            }
            case OpType::AggressiveLimit: {
                // Price through the touch: crosses whatever is at the top.
                const Price px = op.side == Side::Buy ? ba + 1 : bb - 1;
                book.add_limit(next_id, op.side, px, op.qty);
                live.push_back(next_id++);
                break;
            }
            case OpType::Market:
                book.add_market(next_id++, op.side, op.qty);
                break;
            case OpType::Cancel:
                if (!live.empty()) {
                    const auto k = static_cast<std::size_t>(op.pick * static_cast<double>(live.size()));
                    book.cancel(live[k]);   // may be stale (already filled) — realistic
                    live[k] = live.back();
                    live.pop_back();
                }
                break;
        }

        if (sampled) {
            const auto s1 = Clock::now();
            lat_ns.push_back(std::chrono::duration<double, std::nano>(s1 - s0).count());
        }
    }
    const auto t1 = Clock::now();

    // ---- report -------------------------------------------------------------
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(num_ops) / secs / 1e6;
    const auto& st = book.stats();

    std::cout << "orderbook-sim benchmark\n"
              << "-----------------------\n"
              << "operations        : " << num_ops << "\n"
              << "wall time         : " << secs << " s\n"
              << "throughput        : " << mops << " M ops/s\n"
              << "trades generated  : " << st.trade_count << "\n"
              << "volume traded     : " << st.volume << "\n"
              << "open orders (end) : " << book.open_orders() << "\n"
              << "latency  p50      : " << percentile(lat_ns, 0.50) << " ns\n"
              << "latency  p90      : " << percentile(lat_ns, 0.90) << " ns\n"
              << "latency  p99      : " << percentile(lat_ns, 0.99) << " ns\n"
              << "latency  p99.9    : " << percentile(lat_ns, 0.999) << " ns\n";
    return 0;
}
