#pragma once

#include "orderbook/types.hpp"

#include <cstddef>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ob {

// A price-time priority limit order book with an integrated matching engine.
//
// Design
// ------
// * Each side of the book is an ordered map: price level -> FIFO queue of
//   resting orders. Bids are sorted descending, asks ascending, so
//   `begin()` is always the best level on either side.
// * A hash index (order id -> {side, price, list iterator}) gives O(1)
//   expected-time cancels. std::list iterators are stable under
//   insertion/erasure elsewhere in the list, which is what makes this safe.
// * Matching walks the best opposite level front-to-back (oldest first),
//   consuming liquidity until the incoming order is filled or no longer
//   crosses. Trades execute at the *maker's* price.
//
// Complexity (L = number of populated price levels)
// -------------------------------------------------
//   submit (no cross, existing level)   O(log L)
//   submit (no cross, new level)        O(log L)
//   cancel                              O(1) expected; O(log L) when the
//                                       level empties and must be erased
//   match                               O(1) per fill + O(log L) per level
//   best bid / best ask                 O(1)
//
// The engine is deliberately single-threaded: real matching engines are,
// because determinism (a total order over events) is the primary
// correctness requirement. Concurrency belongs at the gateway, not here.
class OrderBook {
public:
    struct Stats {
        std::uint64_t orders_accepted  = 0;
        std::uint64_t orders_rejected  = 0;
        std::uint64_t orders_cancelled = 0;
        std::uint64_t trade_count      = 0;
        Quantity      volume           = 0;
    };

    // Submit a limit order. If marketable it crosses immediately; any
    // remainder rests on the book. Returns the trades generated (possibly
    // empty). Rejected (empty result, nothing rests) if qty == 0 or the id
    // collides with a currently open order.
    std::vector<Trade> add_limit(OrderId id, Side side, Price price, Quantity qty) {
        std::vector<Trade> trades;
        if (!accept(id, qty)) return trades;
        Quantity remaining;
        if (side == Side::Buy) {
            remaining = match(asks_, [price](Price p) { return p <= price; }, id, qty, trades);
            if (remaining > 0) rest(bids_, side, id, price, remaining);
        } else {
            remaining = match(bids_, [price](Price p) { return p >= price; }, id, qty, trades);
            if (remaining > 0) rest(asks_, side, id, price, remaining);
        }
        return trades;
    }

    // Submit a market order. Fills until complete or the opposite side is
    // exhausted; any remainder is discarded (never rests).
    std::vector<Trade> add_market(OrderId id, Side side, Quantity qty) {
        std::vector<Trade> trades;
        if (!accept(id, qty)) return trades;
        if (side == Side::Buy) {
            match(asks_, [](Price) { return true; }, id, qty, trades);
        } else {
            match(bids_, [](Price) { return true; }, id, qty, trades);
        }
        return trades;
    }

    // Immediate-or-cancel limit order: crosses like add_limit, but the
    // unfilled remainder is discarded instead of resting.
    std::vector<Trade> add_ioc(OrderId id, Side side, Price price, Quantity qty) {
        std::vector<Trade> trades;
        if (!accept(id, qty)) return trades;
        if (side == Side::Buy) {
            match(asks_, [price](Price p) { return p <= price; }, id, qty, trades);
        } else {
            match(bids_, [price](Price p) { return p >= price; }, id, qty, trades);
        }
        return trades;
    }

    // Cancel a resting order. Returns false if the id is unknown (never
    // rested, already filled, or already cancelled).
    bool cancel(OrderId id) {
        auto it = index_.find(id);
        if (it == index_.end()) return false;
        const Locator loc = it->second;
        index_.erase(it);
        if (loc.side == Side::Buy) {
            erase_resting(bids_, loc);
        } else {
            erase_resting(asks_, loc);
        }
        ++stats_.orders_cancelled;
        return true;
    }

    // Cancel/replace. Standard exchange semantics: the replacement loses
    // time priority and, if the new price is marketable, trades immediately.
    // Returns false if the original order is not open. If new_qty == 0 the
    // call degenerates to a cancel.
    bool replace(OrderId id, Price new_price, Quantity new_qty, std::vector<Trade>& trades_out) {
        auto it = index_.find(id);
        if (it == index_.end()) return false;
        const Side side = it->second.side;
        cancel(id);
        trades_out = add_limit(id, side, new_price, new_qty);
        return true;
    }

    std::optional<Price> best_bid() const {
        if (bids_.empty()) return std::nullopt;
        return bids_.begin()->first;
    }

    std::optional<Price> best_ask() const {
        if (asks_.empty()) return std::nullopt;
        return asks_.begin()->first;
    }

    std::optional<Price> spread() const {
        const auto b = best_bid();
        const auto a = best_ask();
        if (!b || !a) return std::nullopt;
        return *a - *b;
    }

    // Total resting quantity at an exact price on one side (0 if none).
    Quantity qty_at(Side side, Price price) const {
        if (side == Side::Buy) {
            auto it = bids_.find(price);
            return it == bids_.end() ? 0 : it->second.total_qty;
        }
        auto it = asks_.find(price);
        return it == asks_.end() ? 0 : it->second.total_qty;
    }

    // L2 snapshot: the best `levels` price levels on one side.
    std::vector<LevelInfo> depth(Side side, std::size_t levels) const {
        std::vector<LevelInfo> out;
        out.reserve(levels);
        if (side == Side::Buy) {
            for (const auto& [price, lvl] : bids_) {
                if (out.size() == levels) break;
                out.push_back({price, lvl.total_qty, lvl.fifo.size()});
            }
        } else {
            for (const auto& [price, lvl] : asks_) {
                if (out.size() == levels) break;
                out.push_back({price, lvl.total_qty, lvl.fifo.size()});
            }
        }
        return out;
    }

    std::size_t open_orders() const { return index_.size(); }
    const Stats& stats() const { return stats_; }

private:
    struct Level {
        Quantity total_qty = 0;
        std::list<Order> fifo;  // front = oldest = highest time priority
    };

    using Bids = std::map<Price, Level, std::greater<Price>>;  // begin() = best bid
    using Asks = std::map<Price, Level, std::less<Price>>;     // begin() = best ask

    struct Locator {
        Side side;
        Price price;
        std::list<Order>::iterator it;
    };

    bool accept(OrderId id, Quantity qty) {
        if (qty == 0 || index_.count(id) != 0) {
            ++stats_.orders_rejected;
            return false;
        }
        ++stats_.orders_accepted;
        return true;
    }

    // Match an incoming order for `qty` against the opposite book while
    // `crosses(best level price)` holds. Returns the unfilled remainder.
    template <typename Book, typename Crosses>
    Quantity match(Book& opp, Crosses crosses, OrderId taker_id, Quantity qty,
                   std::vector<Trade>& trades) {
        while (qty > 0 && !opp.empty()) {
            auto lvl_it = opp.begin();
            if (!crosses(lvl_it->first)) break;
            Level& lvl = lvl_it->second;
            while (qty > 0 && !lvl.fifo.empty()) {
                Order& maker = lvl.fifo.front();
                const Quantity fill = qty < maker.qty ? qty : maker.qty;
                maker.qty      -= fill;
                lvl.total_qty  -= fill;
                qty            -= fill;
                trades.push_back(Trade{maker.id, taker_id, lvl_it->first, fill, ++seq_});
                ++stats_.trade_count;
                stats_.volume += fill;
                if (maker.qty == 0) {
                    index_.erase(maker.id);
                    lvl.fifo.pop_front();
                }
            }
            if (lvl.fifo.empty()) opp.erase(lvl_it);
        }
        return qty;
    }

    template <typename Book>
    void rest(Book& book, Side side, OrderId id, Price price, Quantity qty) {
        Level& lvl = book[price];
        lvl.fifo.push_back(Order{id, side, price, qty, ++seq_});
        lvl.total_qty += qty;
        index_.emplace(id, Locator{side, price, std::prev(lvl.fifo.end())});
    }

    template <typename Book>
    void erase_resting(Book& book, const Locator& loc) {
        auto lvl_it = book.find(loc.price);
        lvl_it->second.total_qty -= loc.it->qty;
        lvl_it->second.fifo.erase(loc.it);
        if (lvl_it->second.fifo.empty()) book.erase(lvl_it);
    }

    Bids bids_;
    Asks asks_;
    std::unordered_map<OrderId, Locator> index_;
    SeqNum seq_ = 0;
    Stats stats_;
};

}  // namespace ob
