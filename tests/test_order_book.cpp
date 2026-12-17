// Behavioural unit tests: matching rules, priority, cancels, snapshots.
#include <gtest/gtest.h>

#include "me/order_book.hpp"

using namespace me;

namespace {

class OrderBookTest : public ::testing::Test {
 protected:
  ExecutionResult limit(OrderId id, Side side, Price px, Quantity qty) {
    return book.submit({id, side, OrderType::Limit, px, qty}, trades);
  }
  ExecutionResult market(OrderId id, Side side, Quantity qty) {
    return book.submit({id, side, OrderType::Market, 0, qty}, trades);
  }

  OrderBook book;
  std::vector<Trade> trades;
};

}  // namespace

TEST_F(OrderBookTest, EmptyBookHasNoPrices) {
  EXPECT_FALSE(book.best_bid());
  EXPECT_FALSE(book.best_ask());
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_EQ(book.snapshot(), BookSnapshot{});
}

TEST_F(OrderBookTest, NonCrossingLimitOrdersRest) {
  auto r1 = limit(1, Side::Buy, 100, 10);
  auto r2 = limit(2, Side::Sell, 101, 5);
  EXPECT_EQ(r1.status, OrderStatus::Resting);
  EXPECT_EQ(r2.status, OrderStatus::Resting);
  EXPECT_EQ(r1.remaining, 10);
  EXPECT_TRUE(trades.empty());
  EXPECT_EQ(book.best_bid(), 100);
  EXPECT_EQ(book.best_ask(), 101);
  EXPECT_EQ(book.order_count(), 2u);
}

TEST_F(OrderBookTest, BestPricesTrackMultipleLevels) {
  limit(1, Side::Buy, 98, 1);
  limit(2, Side::Buy, 100, 1);
  limit(3, Side::Buy, 99, 1);
  limit(4, Side::Sell, 105, 1);
  limit(5, Side::Sell, 103, 1);
  limit(6, Side::Sell, 104, 1);
  EXPECT_EQ(book.best_bid(), 100);
  EXPECT_EQ(book.best_ask(), 103);
  auto s = book.snapshot();
  ASSERT_EQ(s.bids.size(), 3u);
  EXPECT_EQ(s.bids[0].price, 100);
  EXPECT_EQ(s.bids[2].price, 98);
  ASSERT_EQ(s.asks.size(), 3u);
  EXPECT_EQ(s.asks[0].price, 103);
  EXPECT_EQ(s.asks[2].price, 105);
}

TEST_F(OrderBookTest, ExactFillRemovesBothOrders) {
  limit(1, Side::Sell, 100, 10);
  auto r = limit(2, Side::Buy, 100, 10);
  EXPECT_EQ(r.status, OrderStatus::Filled);
  EXPECT_EQ(r.filled, 10);
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0], (Trade{1, 2, 1, Side::Buy, 100, 10}));
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_FALSE(book.best_ask());
  EXPECT_FALSE(book.best_bid());
}

TEST_F(OrderBookTest, PartialFillOfRestingOrderLeavesRemainder) {
  limit(1, Side::Sell, 100, 10);
  auto r = limit(2, Side::Buy, 100, 4);
  EXPECT_EQ(r.status, OrderStatus::Filled);
  auto maker = book.find(1);
  ASSERT_TRUE(maker);
  EXPECT_EQ(maker->remaining, 6);
  EXPECT_EQ(book.snapshot().asks[0], (LevelView{100, 6, 1}));
}

TEST_F(OrderBookTest, PartialFillOfIncomingOrderRestsRemainder) {
  limit(1, Side::Sell, 100, 4);
  auto r = limit(2, Side::Buy, 101, 10);
  EXPECT_EQ(r.status, OrderStatus::PartiallyFilled);
  EXPECT_EQ(r.filled, 4);
  EXPECT_EQ(r.remaining, 6);
  EXPECT_EQ(book.best_bid(), 101);  // remainder rests at its own limit price
  EXPECT_FALSE(book.best_ask());
  EXPECT_EQ(book.find(2)->remaining, 6);
}

TEST_F(OrderBookTest, TimePriorityWithinPriceLevel) {
  limit(1, Side::Sell, 100, 5);
  limit(2, Side::Sell, 100, 5);
  limit(3, Side::Sell, 100, 5);
  limit(10, Side::Buy, 100, 7);
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);
  EXPECT_EQ(trades[0].quantity, 5);
  EXPECT_EQ(trades[1].maker_id, 2u);
  EXPECT_EQ(trades[1].quantity, 2);
  auto queue = book.orders_at(Side::Sell, 100);
  ASSERT_EQ(queue.size(), 2u);
  EXPECT_EQ(queue[0].id, 2u);
  EXPECT_EQ(queue[0].remaining, 3);
  EXPECT_EQ(queue[1].id, 3u);
}

TEST_F(OrderBookTest, PartiallyFilledMakerKeepsTimePriority) {
  limit(1, Side::Buy, 100, 10);
  limit(2, Side::Buy, 100, 10);
  limit(3, Side::Sell, 100, 4);  // hits order 1 partially
  trades.clear();
  limit(4, Side::Sell, 100, 7);  // must finish order 1 before touching order 2
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);
  EXPECT_EQ(trades[0].quantity, 6);
  EXPECT_EQ(trades[1].maker_id, 2u);
  EXPECT_EQ(trades[1].quantity, 1);
}

TEST_F(OrderBookTest, PricePriorityBeatsTimePriority) {
  limit(1, Side::Sell, 102, 5);  // older but worse price
  limit(2, Side::Sell, 101, 5);  // newer, better price
  limit(3, Side::Buy, 102, 5);
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].maker_id, 2u);
  EXPECT_EQ(trades[0].price, 101);
}

TEST_F(OrderBookTest, TradesExecuteAtMakerPrice) {
  limit(1, Side::Buy, 100, 5);
  limit(2, Side::Sell, 95, 5);  // willing to sell at 95, gets the resting 100
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].price, 100);
  EXPECT_EQ(trades[0].taker_side, Side::Sell);
}

TEST_F(OrderBookTest, AggressiveOrderSweepsMultipleLevelsUpToLimit) {
  limit(1, Side::Sell, 100, 5);
  limit(2, Side::Sell, 101, 5);
  limit(3, Side::Sell, 102, 5);
  limit(4, Side::Sell, 103, 5);
  auto r = limit(5, Side::Buy, 102, 20);
  ASSERT_EQ(trades.size(), 3u);
  EXPECT_EQ(trades[0].price, 100);
  EXPECT_EQ(trades[1].price, 101);
  EXPECT_EQ(trades[2].price, 102);
  EXPECT_EQ(r.filled, 15);
  EXPECT_EQ(r.status, OrderStatus::PartiallyFilled);
  EXPECT_EQ(book.best_bid(), 102);
  EXPECT_EQ(book.best_ask(), 103);
}

TEST_F(OrderBookTest, MarketOrderFillsAcrossLevels) {
  limit(1, Side::Buy, 100, 5);
  limit(2, Side::Buy, 99, 5);
  auto r = market(3, Side::Sell, 8);
  EXPECT_EQ(r.status, OrderStatus::Filled);
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].price, 100);
  EXPECT_EQ(trades[1].price, 99);
  EXPECT_EQ(trades[1].quantity, 3);
  EXPECT_EQ(book.find(2)->remaining, 2);
}

TEST_F(OrderBookTest, MarketOrderRemainderIsCancelledNotRested) {
  limit(1, Side::Sell, 100, 5);
  auto r = market(2, Side::Buy, 8);
  EXPECT_EQ(r.status, OrderStatus::Cancelled);
  EXPECT_EQ(r.filled, 5);
  EXPECT_EQ(r.remaining, 3);
  EXPECT_FALSE(book.contains(2));
  EXPECT_FALSE(book.best_bid());
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(OrderBookTest, MarketOrderOnEmptyBookIsCancelled) {
  auto r = market(1, Side::Buy, 10);
  EXPECT_EQ(r.status, OrderStatus::Cancelled);
  EXPECT_EQ(r.filled, 0);
  EXPECT_TRUE(trades.empty());
}

TEST_F(OrderBookTest, CancelRemovesOrderAndEmptyLevel) {
  limit(1, Side::Buy, 100, 5);
  limit(2, Side::Buy, 99, 5);
  EXPECT_TRUE(book.cancel(1));
  EXPECT_FALSE(book.contains(1));
  EXPECT_EQ(book.best_bid(), 99);
  EXPECT_EQ(book.level_count(Side::Buy), 1u);
}

TEST_F(OrderBookTest, CancelFromMiddleOfQueuePreservesOrder) {
  limit(1, Side::Sell, 100, 1);
  limit(2, Side::Sell, 100, 2);
  limit(3, Side::Sell, 100, 3);
  EXPECT_TRUE(book.cancel(2));
  auto q = book.orders_at(Side::Sell, 100);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].id, 1u);
  EXPECT_EQ(q[1].id, 3u);
  EXPECT_EQ(book.snapshot().asks[0], (LevelView{100, 4, 2}));
  limit(4, Side::Buy, 100, 4);
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);
  EXPECT_EQ(trades[1].maker_id, 3u);
}

TEST_F(OrderBookTest, CancelHeadAndTailOfQueue) {
  limit(1, Side::Sell, 100, 1);
  limit(2, Side::Sell, 100, 1);
  limit(3, Side::Sell, 100, 1);
  EXPECT_TRUE(book.cancel(1));
  EXPECT_TRUE(book.cancel(3));
  auto q = book.orders_at(Side::Sell, 100);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q[0].id, 2u);
  limit(4, Side::Sell, 100, 1);  // appends behind 2
  q = book.orders_at(Side::Sell, 100);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[1].id, 4u);
}

TEST_F(OrderBookTest, CancelUnknownOrFilledOrderFails) {
  EXPECT_FALSE(book.cancel(42));
  limit(1, Side::Sell, 100, 5);
  limit(2, Side::Buy, 100, 5);
  EXPECT_FALSE(book.cancel(1));  // filled
  EXPECT_FALSE(book.cancel(2));  // filled on arrival, never rested
}

TEST_F(OrderBookTest, SnapshotAggregatesAndRespectsDepth) {
  limit(1, Side::Buy, 100, 5);
  limit(2, Side::Buy, 100, 7);
  limit(3, Side::Buy, 99, 1);
  limit(4, Side::Buy, 98, 1);
  limit(5, Side::Sell, 101, 3);
  auto s = book.snapshot(2);
  ASSERT_EQ(s.bids.size(), 2u);
  EXPECT_EQ(s.bids[0], (LevelView{100, 12, 2}));
  EXPECT_EQ(s.bids[1], (LevelView{99, 1, 1}));
  ASSERT_EQ(s.asks.size(), 1u);
  EXPECT_EQ(book.snapshot(0), BookSnapshot{});
}

TEST_F(OrderBookTest, TradeSequenceNumbersAreMonotonic) {
  for (OrderId i = 1; i <= 5; ++i) limit(i, Side::Sell, 100 + static_cast<Price>(i), 1);
  market(100, Side::Buy, 5);
  ASSERT_EQ(trades.size(), 5u);
  for (std::size_t i = 0; i < trades.size(); ++i) EXPECT_EQ(trades[i].trade_seq, i + 1);
  EXPECT_EQ(book.trades_executed(), 5u);
}

TEST(OrderBookDeterminism, SameInputProducesSameTrades) {
  auto run = [] {
    OrderBook b;
    std::vector<Trade> t;
    for (OrderId i = 1; i <= 200; ++i) {
      const Side side = (i % 3 == 0) ? Side::Buy : Side::Sell;
      const Price px = 1000 + static_cast<Price>((i * 7) % 11) - 5;
      b.submit({i, side, OrderType::Limit, px, static_cast<Quantity>(i % 9 + 1)}, t);
      if (i % 5 == 0) b.cancel(i - 2);
    }
    return std::make_pair(t, b.snapshot());
  };
  EXPECT_EQ(run(), run());
}
