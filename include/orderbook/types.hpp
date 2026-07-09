#pragma once

#include <cstddef>
#include <cstdint>

namespace ob {

// Prices are integer ticks. Real exchanges do not use floating point for
// prices: FP rounding makes price comparison (and therefore matching)
// non-deterministic. Convert to ticks at the boundary of the system.
using OrderId  = std::uint64_t;
using Price    = std::int64_t;
using Quantity = std::uint64_t;
using SeqNum   = std::uint64_t;

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

constexpr Side opposite(Side s) noexcept {
    return s == Side::Buy ? Side::Sell : Side::Buy;
}

struct Order {
    OrderId  id;
    Side     side;
    Price    price;
    Quantity qty;   // remaining (unfilled) quantity
    SeqNum   seq;   // arrival sequence number -> time priority
};

// A fill. `maker` is the resting order that provided liquidity; `taker` is
// the incoming order that removed it. Trades always execute at the maker's
// price (price improvement goes to the taker).
struct Trade {
    OrderId  maker_id;
    OrderId  taker_id;
    Price    price;
    Quantity qty;
    SeqNum   seq;
};

// Aggregated view of one price level, for depth snapshots (L2 data).
struct LevelInfo {
    Price       price;
    Quantity    qty;
    std::size_t order_count;
};

}  // namespace ob
