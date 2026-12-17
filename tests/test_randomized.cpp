// Randomized differential testing against the naive ReferenceBook oracle.
//
// For many seeds, generate a random mix of limit orders, market orders,
// cancels (including of stale/unknown ids), duplicate ids and invalid orders.
// After every single operation the optimized book and the oracle must agree on:
//   * the ExecutionResult / cancel return value,
//   * the exact sequence of trades,
//   * the full aggregated snapshot of both sides,
// and the optimized book must satisfy structural invariants.
//
// Prices are drawn from a narrow band so orders cross often, which exercises
// partial fills, multi-level sweeps and queue priority heavily.
#include <gtest/gtest.h>

#include <random>

#include "me/order_book.hpp"
#include "reference_book.hpp"

using namespace me;

namespace {

void check_invariants(const OrderBook& book) {
  const auto bid = book.best_bid();
  const auto ask = book.best_ask();
  if (bid && ask) {
    ASSERT_LT(*bid, *ask) << "book is crossed";
  }

  const auto snap = book.snapshot();
  std::size_t orders = 0;
  for (std::size_t i = 0; i < snap.bids.size(); ++i) {
    ASSERT_GT(snap.bids[i].quantity, 0);
    ASSERT_GT(snap.bids[i].order_count, 0u);
    if (i > 0) {
      ASSERT_LT(snap.bids[i].price, snap.bids[i - 1].price);
    }
    orders += snap.bids[i].order_count;
  }
  for (std::size_t i = 0; i < snap.asks.size(); ++i) {
    ASSERT_GT(snap.asks[i].quantity, 0);
    ASSERT_GT(snap.asks[i].order_count, 0u);
    if (i > 0) {
      ASSERT_GT(snap.asks[i].price, snap.asks[i - 1].price);
    }
    orders += snap.asks[i].order_count;
  }
  ASSERT_EQ(orders, book.order_count());
}

struct Params {
  std::uint64_t seed;
  int ops;
  Price mid;
  Price band;  // prices in [mid - band, mid + band]
};

void run_differential(const Params& p) {
  std::mt19937_64 rng(p.seed);
  auto uniform = [&](std::int64_t lo, std::int64_t hi) {
    return std::uniform_int_distribution<std::int64_t>(lo, hi)(rng);
  };

  OrderBook book(64);
  oracle::ReferenceBook ref;
  std::vector<Trade> t_book;
  std::vector<Trade> t_ref;
  std::vector<OrderId> issued;
  OrderId next_id = 1;

  for (int op = 0; op < p.ops; ++op) {
    SCOPED_TRACE("seed=" + std::to_string(p.seed) + " op=" + std::to_string(op));
    const auto roll = uniform(0, 99);
    t_book.clear();
    t_ref.clear();

    if (roll < 25 && !issued.empty()) {
      // Cancel a previously issued id (it may already be filled/cancelled).
      const OrderId id = issued[static_cast<std::size_t>(uniform(0, static_cast<std::int64_t>(issued.size()) - 1))];
      ASSERT_EQ(book.cancel(id), ref.cancel(id));
    } else if (roll < 27) {
      // Cancel an id that was never issued.
      const OrderId id = next_id + 1000000;
      ASSERT_EQ(book.cancel(id), ref.cancel(id));
    } else {
      OrderRequest req;
      req.side = uniform(0, 1) ? Side::Buy : Side::Sell;
      req.type = roll < 37 ? OrderType::Market : OrderType::Limit;
      req.price = req.type == OrderType::Limit ? p.mid + uniform(-p.band, p.band) : 0;
      req.quantity = uniform(1, 20);
      if (roll >= 97) req.quantity = uniform(-2, 0);  // invalid
      if (roll == 96 && !issued.empty()) {
        req.id = issued.back();  // possibly-duplicate id
      } else {
        req.id = next_id++;
        issued.push_back(req.id);
      }

      const auto a = book.submit(req, t_book);
      const auto b = ref.submit(req, t_ref);
      ASSERT_EQ(a.status, b.status);
      ASSERT_EQ(a.reject_reason, b.reject_reason);
      ASSERT_EQ(a.filled, b.filled);
      ASSERT_EQ(a.remaining, b.remaining);
      ASSERT_EQ(t_book, t_ref);

      Quantity traded = 0;
      for (const auto& tr : t_book) traded += tr.quantity;
      ASSERT_EQ(traded, a.filled);
    }

    ASSERT_EQ(book.snapshot(), ref.snapshot());
    ASSERT_EQ(book.order_count(), ref.order_count());
    check_invariants(book);
  }
}

}  // namespace

TEST(Randomized, MatchesReferenceNarrowBand) {
  for (std::uint64_t seed = 1; seed <= 40; ++seed) {
    run_differential({seed, 3000, 10000, 5});
    if (HasFatalFailure()) return;
  }
}

TEST(Randomized, MatchesReferenceWideBand) {
  for (std::uint64_t seed = 100; seed <= 120; ++seed) {
    run_differential({seed, 3000, 10000, 200});
    if (HasFatalFailure()) return;
  }
}

TEST(Randomized, MatchesReferenceSinglePrice) {
  // Every order at one price: stresses FIFO queue handling and cancels.
  for (std::uint64_t seed = 500; seed <= 520; ++seed) {
    run_differential({seed, 3000, 10000, 0});
    if (HasFatalFailure()) return;
  }
}
