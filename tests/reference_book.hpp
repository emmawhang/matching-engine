#pragma once
// A deliberately naive order book used as a test oracle.
//
// It stores every resting order in one flat vector and, for each fill, scans
// all orders to find the best one (best price, then lowest sequence number).
// O(N) per fill: far too slow for production, but simple enough to be
// obviously correct by inspection. The randomized tests drive both books with
// identical inputs and require identical trades, results and snapshots.

#include <algorithm>
#include <map>
#include <optional>
#include <vector>

#include "me/order_book.hpp"

namespace me::oracle {

class ReferenceBook {
 public:
  ExecutionResult submit(const OrderRequest& req, std::vector<Trade>& trades) {
    ExecutionResult res;
    if (req.quantity <= 0) {
      res.reject_reason = RejectReason::InvalidQuantity;
      return res;
    }
    if (req.type == OrderType::Limit && req.price <= 0) {
      res.reject_reason = RejectReason::InvalidPrice;
      return res;
    }
    if (find_index(req.id)) {
      res.reject_reason = RejectReason::DuplicateOrderId;
      return res;
    }

    Quantity qty = req.quantity;
    while (qty > 0) {
      auto best = best_opposite(req);
      if (!best) break;
      RefOrder& maker = orders_[*best];
      const Quantity fill = std::min(qty, maker.remaining);
      trades.push_back(Trade{++trade_seq_, req.id, maker.id, req.side, maker.price, fill});
      qty -= fill;
      maker.remaining -= fill;
      if (maker.remaining == 0) orders_.erase(orders_.begin() + static_cast<std::ptrdiff_t>(*best));
    }

    res.filled = req.quantity - qty;
    res.remaining = qty;
    if (qty == 0) {
      res.status = OrderStatus::Filled;
    } else if (req.type == OrderType::Market) {
      res.status = OrderStatus::Cancelled;
    } else {
      orders_.push_back(RefOrder{req.id, req.side, req.price, qty, ++order_seq_});
      res.status = res.filled > 0 ? OrderStatus::PartiallyFilled : OrderStatus::Resting;
    }
    return res;
  }

  bool cancel(OrderId id) {
    auto idx = find_index(id);
    if (!idx) return false;
    orders_.erase(orders_.begin() + static_cast<std::ptrdiff_t>(*idx));
    return true;
  }

  [[nodiscard]] BookSnapshot snapshot() const {
    std::map<Price, LevelView, std::greater<>> bids;
    std::map<Price, LevelView> asks;
    for (const auto& o : orders_) {
      LevelView& l = o.side == Side::Buy ? bids[o.price] : asks[o.price];
      l.price = o.price;
      l.quantity += o.remaining;
      ++l.order_count;
    }
    BookSnapshot s;
    for (const auto& [p, l] : bids) s.bids.push_back(l);
    for (const auto& [p, l] : asks) s.asks.push_back(l);
    return s;
  }

  [[nodiscard]] std::size_t order_count() const { return orders_.size(); }

 private:
  struct RefOrder {
    OrderId id;
    Side side;
    Price price;
    Quantity remaining;
    SeqNum seq;
  };

  std::optional<std::size_t> find_index(OrderId id) const {
    for (std::size_t i = 0; i < orders_.size(); ++i) {
      if (orders_[i].id == id) return i;
    }
    return std::nullopt;
  }

  // Best resting order on the opposite side that the incoming order may trade with.
  std::optional<std::size_t> best_opposite(const OrderRequest& req) const {
    std::optional<std::size_t> best;
    for (std::size_t i = 0; i < orders_.size(); ++i) {
      const RefOrder& o = orders_[i];
      if (o.side == req.side) continue;
      if (req.type == OrderType::Limit) {
        const bool crosses = req.side == Side::Buy ? o.price <= req.price : o.price >= req.price;
        if (!crosses) continue;
      }
      if (!best) {
        best = i;
        continue;
      }
      const RefOrder& b = orders_[*best];
      const bool better_price = req.side == Side::Buy ? o.price < b.price : o.price > b.price;
      if (better_price || (o.price == b.price && o.seq < b.seq)) best = i;
    }
    return best;
  }

  std::vector<RefOrder> orders_;
  SeqNum order_seq_{0};
  SeqNum trade_seq_{0};
};

}  // namespace me::oracle
