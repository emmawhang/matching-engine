#include "me/order_book.hpp"

#include <algorithm>
#include <cassert>
#include <sstream>

namespace me {

// ---------------------------------------------------------------- PriceLevel

void PriceLevel::push_back(Order* o) noexcept {
  o->prev = tail;
  o->next = nullptr;
  o->level = this;
  if (tail) {
    tail->next = o;
  } else {
    head = o;
  }
  tail = o;
  total_quantity += o->remaining;
  ++order_count;
}

void PriceLevel::unlink(Order* o) noexcept {
  assert(o->level == this);
  (o->prev ? o->prev->next : head) = o->next;
  (o->next ? o->next->prev : tail) = o->prev;
  total_quantity -= o->remaining;
  --order_count;
  o->prev = o->next = nullptr;
  o->level = nullptr;
}

// ---------------------------------------------------------------- OrderBook

OrderBook::OrderBook(std::size_t expected_orders) : pool_(expected_orders) {
  index_.reserve(expected_orders);
}

ExecutionResult OrderBook::submit(const OrderRequest& req, std::vector<Trade>& trades) {
  ExecutionResult res;

  // --- Validation: a rejected order must leave the book untouched.
  if (req.quantity <= 0) {
    res.reject_reason = RejectReason::InvalidQuantity;
    return res;
  }
  if (req.type == OrderType::Limit && req.price <= 0) {
    res.reject_reason = RejectReason::InvalidPrice;
    return res;
  }
  if (index_.contains(req.id)) {
    res.reject_reason = RejectReason::DuplicateOrderId;
    return res;
  }

  // --- Match against the opposite side.
  Quantity remaining = req.side == Side::Buy ? match(asks_, req, req.quantity, trades)
                                             : match(bids_, req, req.quantity, trades);
  res.filled = req.quantity - remaining;
  res.remaining = remaining;

  if (remaining == 0) {
    res.status = OrderStatus::Filled;
  } else if (req.type == OrderType::Market) {
    // Market orders never rest: the unfilled remainder is cancelled (IOC).
    res.status = OrderStatus::Cancelled;
  } else {
    if (req.side == Side::Buy) {
      rest(bids_, req, remaining);
    } else {
      rest(asks_, req, remaining);
    }
    res.status = res.filled > 0 ? OrderStatus::PartiallyFilled : OrderStatus::Resting;
  }
  return res;
}

template <typename Levels>
Quantity OrderBook::match(Levels& opposite_levels, const OrderRequest& req, Quantity qty,
                          std::vector<Trade>& trades) {
  // A price "crosses" if the incoming order is willing to trade there.
  // Buy limit crosses asks <= limit; sell limit crosses bids >= limit.
  // Market orders cross every price.
  const auto crosses = [&](Price level_price) {
    if (req.type == OrderType::Market) return true;
    return req.side == Side::Buy ? level_price <= req.price : level_price >= req.price;
  };

  while (qty > 0 && !opposite_levels.empty()) {
    auto level_it = opposite_levels.begin();  // best price on the opposite side
    PriceLevel& level = level_it->second;
    if (!crosses(level.price)) break;

    // Walk the FIFO from the oldest order: this *is* time priority.
    while (qty > 0 && !level.empty()) {
      Order* maker = level.head;
      const Quantity fill = std::min(qty, maker->remaining);

      // Trades execute at the resting (maker) order's price.
      trades.push_back(Trade{++trade_seq_, req.id, maker->id, req.side, level.price, fill});

      qty -= fill;
      maker->remaining -= fill;
      level.total_quantity -= fill;

      if (maker->remaining == 0) {
        // Fully filled maker: unlink (remaining is already 0, so total is unaffected).
        level.unlink(maker);
        index_.erase(maker->id);
        pool_.release(maker);
      }
    }
    if (level.empty()) opposite_levels.erase(level_it);
  }
  return qty;
}

template <typename Levels>
void OrderBook::rest(Levels& levels, const OrderRequest& req, Quantity qty) {
  Order* o = pool_.allocate();
  o->id = req.id;
  o->side = req.side;
  o->price = req.price;
  o->remaining = qty;
  o->seq = ++order_seq_;

  // try_emplace: one O(log P) search that either finds or creates the level.
  auto [it, inserted] = levels.try_emplace(req.price);
  if (inserted) it->second.price = req.price;
  it->second.push_back(o);
  index_.emplace(req.id, o);
}

bool OrderBook::cancel(OrderId id) {
  const auto it = index_.find(id);
  if (it == index_.end()) return false;

  Order* o = it->second;
  PriceLevel* level = o->level;
  const Price price = o->price;
  const Side side = o->side;

  level->unlink(o);
  index_.erase(it);
  pool_.release(o);

  if (level->empty()) {
    if (side == Side::Buy) {
      bids_.erase(price);
    } else {
      asks_.erase(price);
    }
  }
  return true;
}

std::optional<Price> OrderBook::best_bid() const {
  if (bids_.empty()) return std::nullopt;
  return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
  if (asks_.empty()) return std::nullopt;
  return asks_.begin()->first;
}

std::optional<OrderInfo> OrderBook::find(OrderId id) const {
  const auto it = index_.find(id);
  if (it == index_.end()) return std::nullopt;
  const Order* o = it->second;
  return OrderInfo{o->id, o->side, o->price, o->remaining, o->seq};
}

template <typename Levels>
void OrderBook::append_levels(const Levels& levels, std::size_t depth,
                              std::vector<LevelView>& out) {
  out.reserve(std::min(depth, levels.size()));
  for (const auto& [price, level] : levels) {
    if (out.size() >= depth) break;
    out.push_back(LevelView{price, level.total_quantity, level.order_count});
  }
}

BookSnapshot OrderBook::snapshot(std::size_t depth) const {
  BookSnapshot s;
  append_levels(bids_, depth, s.bids);
  append_levels(asks_, depth, s.asks);
  return s;
}

std::vector<OrderInfo> OrderBook::orders_at(Side side, Price price) const {
  std::vector<OrderInfo> out;
  const PriceLevel* level = nullptr;
  if (side == Side::Buy) {
    if (auto it = bids_.find(price); it != bids_.end()) level = &it->second;
  } else {
    if (auto it = asks_.find(price); it != asks_.end()) level = &it->second;
  }
  if (!level) return out;
  for (const Order* o = level->head; o; o = o->next) {
    out.push_back(OrderInfo{o->id, o->side, o->price, o->remaining, o->seq});
  }
  return out;
}

std::string BookSnapshot::to_string() const {
  std::ostringstream os;
  os << "      ASKS (price x qty [orders])\n";
  for (auto it = asks.rbegin(); it != asks.rend(); ++it) {
    os << "      " << it->price << " x " << it->quantity << " [" << it->order_count << "]\n";
  }
  os << "  ---------------------------\n";
  for (const auto& l : bids) {
    os << "      " << l.price << " x " << l.quantity << " [" << l.order_count << "]\n";
  }
  os << "      BIDS\n";
  return os.str();
}

}  // namespace me
