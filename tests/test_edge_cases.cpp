// Validation and boundary conditions.
#include <gtest/gtest.h>

#include <limits>

#include "me/order_book.hpp"

using namespace me;

namespace {
OrderRequest L(OrderId id, Side s, Price p, Quantity q) { return {id, s, OrderType::Limit, p, q}; }
OrderRequest M(OrderId id, Side s, Quantity q) { return {id, s, OrderType::Market, 0, q}; }
}  // namespace

TEST(EdgeCases, ZeroAndNegativeQuantityRejected) {
  OrderBook b;
  std::vector<Trade> t;
  for (Quantity q : {Quantity{0}, Quantity{-1}, std::numeric_limits<Quantity>::min()}) {
    auto r = b.submit(L(1, Side::Buy, 100, q), t);
    EXPECT_EQ(r.status, OrderStatus::Rejected);
    EXPECT_EQ(r.reject_reason, RejectReason::InvalidQuantity);
    r = b.submit(M(2, Side::Sell, q), t);
    EXPECT_EQ(r.reject_reason, RejectReason::InvalidQuantity);
  }
  EXPECT_EQ(b.order_count(), 0u);
}

TEST(EdgeCases, NonPositiveLimitPriceRejected) {
  OrderBook b;
  std::vector<Trade> t;
  EXPECT_EQ(b.submit(L(1, Side::Buy, 0, 5), t).reject_reason, RejectReason::InvalidPrice);
  EXPECT_EQ(b.submit(L(2, Side::Sell, -10, 5), t).reject_reason, RejectReason::InvalidPrice);
  EXPECT_EQ(b.order_count(), 0u);
}

TEST(EdgeCases, MarketOrderIgnoresPriceField) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Sell, 100, 5), t);
  auto r = b.submit({2, Side::Buy, OrderType::Market, -999, 5}, t);
  EXPECT_EQ(r.status, OrderStatus::Filled);
}

TEST(EdgeCases, DuplicateLiveIdRejectedAndBookUnchanged) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Sell, 100, 5), t);
  const auto before = b.snapshot();
  // Would cross if accepted; must be rejected before any matching happens.
  auto r = b.submit(L(1, Side::Buy, 100, 5), t);
  EXPECT_EQ(r.status, OrderStatus::Rejected);
  EXPECT_EQ(r.reject_reason, RejectReason::DuplicateOrderId);
  EXPECT_TRUE(t.empty());
  EXPECT_EQ(b.snapshot(), before);
}

TEST(EdgeCases, IdMayBeReusedAfterOrderLeavesBook) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Sell, 100, 5), t);
  ASSERT_TRUE(b.cancel(1));
  EXPECT_EQ(b.submit(L(1, Side::Sell, 101, 5), t).status, OrderStatus::Resting);
  EXPECT_EQ(b.find(1)->price, 101);
}

TEST(EdgeCases, ExtremeIdsAndPrices) {
  OrderBook b;
  std::vector<Trade> t;
  const OrderId max_id = std::numeric_limits<OrderId>::max();
  const Price max_px = std::numeric_limits<Price>::max();
  EXPECT_EQ(b.submit(L(0, Side::Sell, max_px, 1), t).status, OrderStatus::Resting);
  EXPECT_EQ(b.submit(L(max_id, Side::Buy, 1, 1), t).status, OrderStatus::Resting);
  EXPECT_EQ(b.best_ask(), max_px);
  EXPECT_EQ(b.best_bid(), 1);
  EXPECT_EQ(b.submit(M(5, Side::Buy, 1), t).status, OrderStatus::Filled);
  EXPECT_EQ(t.back().price, max_px);
}

TEST(EdgeCases, LargeQuantitiesDoNotOverflowLevelTotals) {
  OrderBook b;
  std::vector<Trade> t;
  const Quantity big = Quantity{1} << 60;
  b.submit(L(1, Side::Buy, 100, big), t);
  b.submit(L(2, Side::Buy, 100, big), t);
  EXPECT_EQ(b.snapshot().bids[0].quantity, big * 2);
  b.submit(L(3, Side::Sell, 100, big + 1), t);
  EXPECT_EQ(b.snapshot().bids[0].quantity, big - 1);
}

TEST(EdgeCases, CancelLastOrderAtBestUpdatesBest) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Sell, 101, 1), t);
  b.submit(L(2, Side::Sell, 105, 1), t);
  b.cancel(1);
  EXPECT_EQ(b.best_ask(), 105);
  b.cancel(2);
  EXPECT_FALSE(b.best_ask());
  EXPECT_EQ(b.level_count(Side::Sell), 0u);
}

TEST(EdgeCases, LevelRecreatedAfterEmptyingHasFreshQueue) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Buy, 100, 1), t);
  b.submit(L(2, Side::Sell, 100, 1), t);  // empties level 100
  EXPECT_EQ(b.level_count(Side::Buy), 0u);
  b.submit(L(3, Side::Buy, 100, 2), t);
  b.submit(L(4, Side::Buy, 100, 2), t);
  auto q = b.orders_at(Side::Buy, 100);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].id, 3u);
  EXPECT_EQ(b.snapshot().bids[0], (LevelView{100, 4, 2}));
}

TEST(EdgeCases, SweepManyLevels) {
  OrderBook b;
  std::vector<Trade> t;
  constexpr int kLevels = 1000;
  for (int i = 0; i < kLevels; ++i) b.submit(L(static_cast<OrderId>(i), Side::Sell, 1000 + i, 1), t);
  auto r = b.submit(M(999999, Side::Buy, kLevels), t);
  EXPECT_EQ(r.status, OrderStatus::Filled);
  EXPECT_EQ(t.size(), static_cast<std::size_t>(kLevels));
  EXPECT_EQ(b.order_count(), 0u);
  EXPECT_EQ(b.level_count(Side::Sell), 0u);
}

TEST(EdgeCases, PoolRecyclesNodesAcrossManyCycles) {
  OrderBook b(16);  // tiny hint: forces pool growth and reuse
  std::vector<Trade> t;
  for (OrderId i = 0; i < 100000; ++i) {
    b.submit(L(i, Side::Buy, 100 + static_cast<Price>(i % 7), 1), t);
    if (i % 2 == 1) {
      ASSERT_TRUE(b.cancel(i - 1));
      ASSERT_TRUE(b.cancel(i));
    }
  }
  EXPECT_EQ(b.order_count(), 0u);
  EXPECT_EQ(b.level_count(Side::Buy), 0u);
}

TEST(EdgeCases, BookIsNeverCrossedAfterLimitOrders) {
  OrderBook b;
  std::vector<Trade> t;
  b.submit(L(1, Side::Sell, 100, 5), t);
  b.submit(L(2, Side::Buy, 105, 10), t);  // crosses, remainder rests at 105
  ASSERT_TRUE(b.best_bid());
  EXPECT_FALSE(b.best_ask());
  b.submit(L(3, Side::Sell, 103, 2), t);  // crosses the 105 bid
  EXPECT_EQ(b.find(2)->remaining, 3);
  EXPECT_FALSE(b.best_ask());
}
