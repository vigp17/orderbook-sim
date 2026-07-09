// Correctness tests for the matching engine.
//
// Organized the way an exchange certification suite would be:
//   1. Resting / quoting behavior
//   2. Matching semantics (full, partial, sweeps, trade pricing)
//   3. Priority rules (price priority, time priority, loss of priority)
//   4. Order lifecycle (cancel, replace, IOC, market)
//   5. Input validation
//   6. Randomized invariant test (the book must never be crossed)

#include "orderbook/order_book.hpp"

#include <gtest/gtest.h>

#include <random>
#include <vector>

using ob::OrderBook;
using ob::Price;
using ob::Quantity;
using ob::Side;
using ob::Trade;

// ---------------------------------------------------------------- resting

TEST(Resting, NonMarketableLimitRestsWithoutTrading) {
    OrderBook book;
    auto t1 = book.add_limit(1, Side::Buy, 100, 10);
    auto t2 = book.add_limit(2, Side::Sell, 105, 5);
    EXPECT_TRUE(t1.empty());
    EXPECT_TRUE(t2.empty());
    EXPECT_EQ(book.best_bid(), 100);
    EXPECT_EQ(book.best_ask(), 105);
    EXPECT_EQ(book.spread(), 5);
    EXPECT_EQ(book.open_orders(), 2u);
}

TEST(Resting, BestPricesTrackInsertions) {
    OrderBook book;
    book.add_limit(1, Side::Buy, 100, 10);
    book.add_limit(2, Side::Buy, 102, 10);   // better bid
    book.add_limit(3, Side::Sell, 110, 10);
    book.add_limit(4, Side::Sell, 108, 10);  // better ask
    EXPECT_EQ(book.best_bid(), 102);
    EXPECT_EQ(book.best_ask(), 108);
}

TEST(Resting, EmptyBookHasNoQuotes) {
    OrderBook book;
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_FALSE(book.spread().has_value());
}

// ---------------------------------------------------------------- matching

TEST(Matching, ExactCrossFillsBothCompletely) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 10);
    auto trades = book.add_limit(2, Side::Buy, 100, 10);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_id, 1u);
    EXPECT_EQ(trades[0].taker_id, 2u);
    EXPECT_EQ(trades[0].price, 100);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(book.open_orders(), 0u);
}

TEST(Matching, TradeExecutesAtMakerPrice) {
    // Resting ask at 100; aggressive buy limit at 105 -> trade prints at 100.
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 10);
    auto trades = book.add_limit(2, Side::Buy, 105, 10);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].price, 100);
}

TEST(Matching, PartialFillTakerRemainderRests) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 4);
    auto trades = book.add_limit(2, Side::Buy, 100, 10);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].qty, 4u);
    // 6 lots of the buy rest at 100.
    EXPECT_EQ(book.best_bid(), 100);
    EXPECT_EQ(book.qty_at(Side::Buy, 100), 6u);
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST(Matching, PartialFillMakerRemainderStays) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 10);
    auto trades = book.add_limit(2, Side::Buy, 100, 4);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].qty, 4u);
    EXPECT_EQ(book.qty_at(Side::Sell, 100), 6u);
    EXPECT_EQ(book.open_orders(), 1u);
}

TEST(Matching, AggressiveLimitSweepsMultipleLevels) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    book.add_limit(2, Side::Sell, 101, 5);
    book.add_limit(3, Side::Sell, 102, 5);
    auto trades = book.add_limit(4, Side::Buy, 101, 12);
    // Fills 5 @ 100 and 5 @ 101; the last 2 lots rest at 101 (102 doesn't cross).
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].price, 100);
    EXPECT_EQ(trades[1].price, 101);
    EXPECT_EQ(book.qty_at(Side::Buy, 101), 2u);
    EXPECT_EQ(book.best_ask(), 102);
}

TEST(Matching, SellSideSymmetry) {
    OrderBook book;
    book.add_limit(1, Side::Buy, 100, 5);
    book.add_limit(2, Side::Buy, 99, 5);
    auto trades = book.add_limit(3, Side::Sell, 99, 8);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].price, 100);  // best bid first
    EXPECT_EQ(trades[0].qty, 5u);
    EXPECT_EQ(trades[1].price, 99);
    EXPECT_EQ(trades[1].qty, 3u);
    EXPECT_EQ(book.qty_at(Side::Buy, 99), 2u);
}

// ---------------------------------------------------------------- priority

TEST(Priority, FifoWithinPriceLevel) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);  // older
    book.add_limit(2, Side::Sell, 100, 5);  // newer, same price
    auto trades = book.add_limit(3, Side::Buy, 100, 7);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_id, 1u);  // oldest fills first
    EXPECT_EQ(trades[0].qty, 5u);
    EXPECT_EQ(trades[1].maker_id, 2u);
    EXPECT_EQ(trades[1].qty, 2u);
}

TEST(Priority, BetterPriceBeatsOlderTime) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 101, 5);  // older but worse price
    book.add_limit(2, Side::Sell, 100, 5);  // newer, better price
    auto trades = book.add_limit(3, Side::Buy, 101, 5);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_id, 2u);
    EXPECT_EQ(trades[0].price, 100);
}

TEST(Priority, ReplaceLosesTimePriority) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    book.add_limit(2, Side::Sell, 100, 5);
    // Order 1 is replaced at the same price -> goes behind order 2.
    std::vector<Trade> rt;
    ASSERT_TRUE(book.replace(1, 100, 5, rt));
    EXPECT_TRUE(rt.empty());
    auto trades = book.add_limit(3, Side::Buy, 100, 5);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_id, 2u);  // order 2 now has priority
}

// ---------------------------------------------------------------- lifecycle

TEST(Lifecycle, CancelRemovesOrderAndLevel) {
    OrderBook book;
    book.add_limit(1, Side::Buy, 100, 10);
    EXPECT_TRUE(book.cancel(1));
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.open_orders(), 0u);
    EXPECT_FALSE(book.cancel(1));  // double cancel fails
}

TEST(Lifecycle, CancelUnknownIdFails) {
    OrderBook book;
    EXPECT_FALSE(book.cancel(42));
}

TEST(Lifecycle, CancelledOrderCannotBeFilled) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    book.add_limit(2, Side::Sell, 100, 5);
    book.cancel(1);
    auto trades = book.add_limit(3, Side::Buy, 100, 5);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_id, 2u);
}

TEST(Lifecycle, MarketOrderConsumesBestPrices) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    book.add_limit(2, Side::Sell, 101, 5);
    auto trades = book.add_market(3, Side::Buy, 8);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].price, 100);
    EXPECT_EQ(trades[1].price, 101);
    EXPECT_EQ(book.qty_at(Side::Sell, 101), 2u);
}

TEST(Lifecycle, MarketOrderRemainderNeverRests) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    auto trades = book.add_market(2, Side::Buy, 20);  // only 5 available
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].qty, 5u);
    EXPECT_EQ(book.open_orders(), 0u);  // remainder discarded
    EXPECT_FALSE(book.best_bid().has_value());
}

TEST(Lifecycle, MarketOrderOnEmptyBookDoesNothing) {
    OrderBook book;
    auto trades = book.add_market(1, Side::Buy, 10);
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.open_orders(), 0u);
}

TEST(Lifecycle, IocFillsThenDiscardsRemainder) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 5);
    auto trades = book.add_ioc(2, Side::Buy, 100, 8);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].qty, 5u);
    EXPECT_EQ(book.open_orders(), 0u);  // no bid rested
}

TEST(Lifecycle, ReplaceToMarketablePriceTradesImmediately) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 105, 5);
    book.add_limit(2, Side::Buy, 100, 5);
    std::vector<Trade> rt;
    ASSERT_TRUE(book.replace(2, 105, 5, rt));  // reprice bid up to the ask
    ASSERT_EQ(rt.size(), 1u);
    EXPECT_EQ(rt[0].maker_id, 1u);
    EXPECT_EQ(rt[0].price, 105);
    EXPECT_EQ(book.open_orders(), 0u);
}

TEST(Lifecycle, ReplaceUnknownIdFails) {
    OrderBook book;
    std::vector<Trade> rt;
    EXPECT_FALSE(book.replace(7, 100, 5, rt));
}

// ---------------------------------------------------------------- validation

TEST(Validation, ZeroQuantityRejected) {
    OrderBook book;
    auto trades = book.add_limit(1, Side::Buy, 100, 0);
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.open_orders(), 0u);
    EXPECT_EQ(book.stats().orders_rejected, 1u);
}

TEST(Validation, DuplicateOpenIdRejected) {
    OrderBook book;
    book.add_limit(1, Side::Buy, 100, 10);
    auto trades = book.add_limit(1, Side::Buy, 101, 10);  // id 1 still open
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.best_bid(), 100);  // book unchanged
    EXPECT_EQ(book.stats().orders_rejected, 1u);
}

TEST(Validation, StatsAccounting) {
    OrderBook book;
    book.add_limit(1, Side::Sell, 100, 10);
    book.add_limit(2, Side::Buy, 100, 4);
    book.add_limit(3, Side::Buy, 99, 5);
    book.cancel(3);
    const auto& s = book.stats();
    EXPECT_EQ(s.orders_accepted, 3u);
    EXPECT_EQ(s.orders_cancelled, 1u);
    EXPECT_EQ(s.trade_count, 1u);
    EXPECT_EQ(s.volume, 4u);
}

// ---------------------------------------------------------------- depth

TEST(Depth, SnapshotAggregatesLevels) {
    OrderBook book;
    book.add_limit(1, Side::Buy, 100, 10);
    book.add_limit(2, Side::Buy, 100, 5);   // same level, 2 orders
    book.add_limit(3, Side::Buy, 99, 7);
    book.add_limit(4, Side::Buy, 98, 3);
    auto d = book.depth(Side::Buy, 2);
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d[0].price, 100);
    EXPECT_EQ(d[0].qty, 15u);
    EXPECT_EQ(d[0].order_count, 2u);
    EXPECT_EQ(d[1].price, 99);
    EXPECT_EQ(d[1].qty, 7u);
}

// ------------------------------------------------------- invariant fuzzing

// 200k random operations. After every single operation the book must
// satisfy its core invariant: it is never crossed (best bid < best ask).
// A crossed book means the matching engine failed to match marketable
// orders — the canonical order book bug.
TEST(Fuzz, BookIsNeverCrossedUnderRandomFlow) {
    OrderBook book;
    std::mt19937_64 rng(20260706);
    std::uniform_int_distribution<int>  op_dist(0, 99);
    std::uniform_int_distribution<int>  side_dist(0, 1);
    std::normal_distribution<double>    px_dist(1000.0, 15.0);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    std::vector<ob::OrderId> ids;
    ob::OrderId next_id = 1;

    for (int i = 0; i < 200000; ++i) {
        const int op = op_dist(rng);
        const Side side = side_dist(rng) == 0 ? Side::Buy : Side::Sell;
        const auto px = static_cast<Price>(px_dist(rng));
        if (op < 60) {                    // 60% limit order
            book.add_limit(next_id, side, px, qty_dist(rng));
            ids.push_back(next_id++);
        } else if (op < 75) {             // 15% IOC
            book.add_ioc(next_id++, side, px, qty_dist(rng));
        } else if (op < 85) {             // 10% market
            book.add_market(next_id++, side, qty_dist(rng));
        } else if (!ids.empty()) {        // 15% cancel a (possibly stale) id
            std::uniform_int_distribution<std::size_t> pick(0, ids.size() - 1);
            const std::size_t k = pick(rng);
            book.cancel(ids[k]);
            ids[k] = ids.back();
            ids.pop_back();
        }

        const auto b = book.best_bid();
        const auto a = book.best_ask();
        if (b && a) {
            ASSERT_LT(*b, *a) << "book crossed after operation " << i;
        }
    }

    // Depth totals must be consistent with per-price queries.
    for (const auto& lvl : book.depth(Side::Buy, 10)) {
        EXPECT_EQ(book.qty_at(Side::Buy, lvl.price), lvl.qty);
        EXPECT_GT(lvl.order_count, 0u);
    }
    for (const auto& lvl : book.depth(Side::Sell, 10)) {
        EXPECT_EQ(book.qty_at(Side::Sell, lvl.price), lvl.qty);
        EXPECT_GT(lvl.order_count, 0u);
    }
}
