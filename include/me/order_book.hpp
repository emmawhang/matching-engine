#pragma once
// Limit order book for a single instrument with price-time priority matching.
//
// Data structures (P = number of distinct price levels on a side, N = live orders)
// -------------------------------------------------------------------------------
//   bids_  : std::map<Price, PriceLevel, std::greater<>>   best bid = begin()
//   asks_  : std::map<Price, PriceLevel, std::less<>>      best ask = begin()
//   level  : intrusive doubly linked FIFO of Order nodes (head = oldest)
//   index_ : std::unordered_map<OrderId, Order*>           O(1) average lookup
//   pool_  : ObjectPool<Order>                             O(1) node alloc/free
//
// Operation costs
//   best bid/ask ............ O(1)   (map::begin)
//   add limit, new level .... O(log P) map insert + O(1) list append
//   add limit, existing lvl . O(log P) map find   + O(1) list append
//   cancel .................. O(1) avg hash lookup + O(1) unlink
//                             (+ O(log P) map erase, only if the level empties)
//   match ................... O(F + L) for F fills and L levels emptied
//
// Why a balanced tree (std::map) for price levels?
//   It keeps levels sorted with stable iterators/references and cheap
//   insert/erase anywhere. Alternatives and trade-offs are discussed in README:
//   a flat array indexed by tick is O(1) but needs a bounded price band; a sorted
//   vector is cache-friendly but O(P) insert in the middle.
//
// Why intrusive lists inside each level?
//   std::list or std::deque would need a second lookup to find an order's
//   position on cancel. With prev/next pointers stored in the Order itself and
//   an Order* in the hash index, cancel is a constant-time unlink without
//   scanning the queue.

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "me/object_pool.hpp"
#include "me/types.hpp"

namespace me {

struct PriceLevel;

// A resting order. Lives in the pool; linked into exactly one PriceLevel.
struct Order {
  OrderId id{};
  Side side{Side::Buy};
  Price price{};
  Quantity remaining{};
  SeqNum seq{};  // arrival sequence: lower = earlier = higher time priority
  Order* prev{nullptr};
  Order* next{nullptr};
  PriceLevel* level{nullptr};
};

// All resting orders at one price, oldest first.
struct PriceLevel {
  Price price{};
  Quantity total_quantity{};
  std::size_t order_count{};
  Order* head{nullptr};
  Order* tail{nullptr};

  [[nodiscard]] bool empty() const noexcept { return head == nullptr; }
  void push_back(Order* o) noexcept;
  void unlink(Order* o) noexcept;
};

// Aggregated view of one price level, used for snapshots / market data.
struct LevelView {
  Price price{};
  Quantity quantity{};
  std::size_t order_count{};
  friend bool operator==(const LevelView&, const LevelView&) = default;
};

struct BookSnapshot {
  std::vector<LevelView> bids;  // best (highest) first
  std::vector<LevelView> asks;  // best (lowest) first
  friend bool operator==(const BookSnapshot&, const BookSnapshot&) = default;
  [[nodiscard]] std::string to_string() const;
};

// Read-only view of a resting order, for queries and tests.
struct OrderInfo {
  OrderId id{};
  Side side{Side::Buy};
  Price price{};
  Quantity remaining{};
  SeqNum seq{};
};

class OrderBook {
 public:
  // `expected_orders` pre-sizes the hash index and node pool to avoid rehash /
  // allocation on the hot path. It is a hint, not a limit.
  explicit OrderBook(std::size_t expected_orders = 1 << 16);

  OrderBook(const OrderBook&) = delete;
  OrderBook& operator=(const OrderBook&) = delete;

  // Submit a new order. Any fills are appended to `trades` (the vector is not
  // cleared), letting the caller reuse one buffer and avoid allocation.
  ExecutionResult submit(const OrderRequest& req, std::vector<Trade>& trades);

  // Remove a resting order. Returns false if the id is not resting (unknown,
  // already filled, or already cancelled).
  bool cancel(OrderId id);

  [[nodiscard]] std::optional<Price> best_bid() const;
  [[nodiscard]] std::optional<Price> best_ask() const;
  [[nodiscard]] std::optional<OrderInfo> find(OrderId id) const;
  [[nodiscard]] bool contains(OrderId id) const { return index_.contains(id); }
  [[nodiscard]] std::size_t order_count() const noexcept { return index_.size(); }
  [[nodiscard]] std::size_t level_count(Side side) const noexcept {
    return side == Side::Buy ? bids_.size() : asks_.size();
  }
  [[nodiscard]] SeqNum trades_executed() const noexcept { return trade_seq_; }

  // Top `depth` levels per side (default: all levels).
  [[nodiscard]] BookSnapshot snapshot(std::size_t depth = static_cast<std::size_t>(-1)) const;

  // Orders resting at one price, oldest first (exposes FIFO order for tests).
  [[nodiscard]] std::vector<OrderInfo> orders_at(Side side, Price price) const;

 private:
  using BidLevels = std::map<Price, PriceLevel, std::greater<>>;
  using AskLevels = std::map<Price, PriceLevel, std::less<>>;

  // Match an incoming order against the opposite side; returns unfilled qty.
  template <typename Levels>
  Quantity match(Levels& opposite_levels, const OrderRequest& req, Quantity qty,
                 std::vector<Trade>& trades);

  template <typename Levels>
  void rest(Levels& levels, const OrderRequest& req, Quantity qty);

  template <typename Levels>
  static void append_levels(const Levels& levels, std::size_t depth, std::vector<LevelView>& out);

  BidLevels bids_;
  AskLevels asks_;
  std::unordered_map<OrderId, Order*> index_;
  ObjectPool<Order> pool_;
  SeqNum order_seq_{0};
  SeqNum trade_seq_{0};
};

}  // namespace me
