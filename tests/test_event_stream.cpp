#include <gtest/gtest.h>

#include <sstream>
#include <stdexcept>

#include "me/event_stream.hpp"

using namespace me;

TEST(EventStream, ParsesAddsCancelsCommentsAndCrlf) {
  std::istringstream in(
      "# header comment\n"
      "A,1,B,L,10050,100\r\n"
      "\n"
      "A,2,S,M,0,5\n"
      "C,1\n");
  const auto ev = parse_events(in);
  ASSERT_EQ(ev.size(), 3u);
  EXPECT_EQ(ev[0].kind, Event::Kind::Add);
  EXPECT_EQ(ev[0].order.id, 1u);
  EXPECT_EQ(ev[0].order.side, Side::Buy);
  EXPECT_EQ(ev[0].order.type, OrderType::Limit);
  EXPECT_EQ(ev[0].order.price, 10050);
  EXPECT_EQ(ev[0].order.quantity, 100);
  EXPECT_EQ(ev[1].order.side, Side::Sell);
  EXPECT_EQ(ev[1].order.type, OrderType::Market);
  EXPECT_EQ(ev[2].kind, Event::Kind::Cancel);
  EXPECT_EQ(ev[2].order.id, 1u);
}

TEST(EventStream, RejectsMalformedLines) {
  for (const char* bad : {"X,1\n", "A,1,Q,L,1,1\n", "A,1,B,Z,1,1\n", "A,1,B,L,abc,1\n",
                          "A,1,B,L,1,1,extra\n", "C,\n", "A,1,B,L,1\n"}) {
    std::istringstream in(bad);
    EXPECT_THROW(parse_events(in), std::runtime_error) << bad;
  }
}

TEST(EventStream, ApplyDrivesTheBook) {
  std::istringstream in("A,1,S,L,100,5\nA,2,B,L,100,3\nC,1\nC,1\n");
  const auto ev = parse_events(in);
  OrderBook book;
  std::vector<Trade> trades;
  EXPECT_TRUE(apply(book, ev[0], trades));
  EXPECT_TRUE(apply(book, ev[1], trades));
  EXPECT_TRUE(apply(book, ev[2], trades));
  EXPECT_FALSE(apply(book, ev[3], trades));
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].quantity, 3);
  EXPECT_EQ(book.order_count(), 0u);
}
