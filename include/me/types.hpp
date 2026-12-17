#pragma once
// Core value types shared by the whole engine.
//
// Design notes
// ------------
// * Prices are integer ticks. A tick is the minimum price increment of the
//   instrument (e.g. $0.01). Storing ticks as int64_t makes price comparison and
//   equality exact; floating point would let 0.1 + 0.2 != 0.3 split one price
//   level into two, which breaks price-time priority.
// * Quantities are also integers (shares/contracts/lots).
// * Time priority uses a monotonically increasing sequence number assigned by
//   the book, not a wall-clock timestamp. That makes matching fully
//   deterministic: replaying the same input always yields identical trades.

#include <cstdint>
#include <string_view>

namespace me {

using Price = std::int64_t;     // price in ticks
using Quantity = std::int64_t;  // quantity in lots; always > 0 for live orders
using OrderId = std::uint64_t;  // client-supplied, unique among live orders
using SeqNum = std::uint64_t;   // book-assigned arrival order

enum class Side : std::uint8_t { Buy, Sell };

// Limit: trade at `price` or better, rest any remainder on the book.
// Market: trade at any price against resting liquidity; any unfilled remainder
//         is cancelled (immediate-or-cancel semantics). Market orders never rest.
enum class OrderType : std::uint8_t { Limit, Market };

enum class OrderStatus : std::uint8_t {
  Resting,          // no fills, now on the book
  PartiallyFilled,  // some fills, remainder resting on the book
  Filled,           // fully executed
  Cancelled,        // market order: unfilled remainder discarded (may have partial fills)
  Rejected          // invalid request, book unchanged
};

enum class RejectReason : std::uint8_t {
  None,
  DuplicateOrderId,
  InvalidQuantity,
  InvalidPrice
};

struct OrderRequest {
  OrderId id{};
  Side side{Side::Buy};
  OrderType type{OrderType::Limit};
  Price price{};  // ignored for market orders
  Quantity quantity{};
};

// Outcome of submitting one order.
struct ExecutionResult {
  OrderStatus status{OrderStatus::Rejected};
  RejectReason reject_reason{RejectReason::None};
  Quantity filled{};     // total quantity executed by this order
  Quantity remaining{};  // quantity left resting (limit) or cancelled (market)
};

// One fill between an incoming (aggressor/taker) order and a resting (maker)
// order. Trades always execute at the maker's price.
struct Trade {
  SeqNum trade_seq{};   // 1, 2, 3, ... per book
  OrderId taker_id{};
  OrderId maker_id{};
  Side taker_side{Side::Buy};
  Price price{};
  Quantity quantity{};

  friend bool operator==(const Trade&, const Trade&) = default;
};

constexpr Side opposite(Side s) noexcept { return s == Side::Buy ? Side::Sell : Side::Buy; }

constexpr std::string_view to_string(Side s) noexcept { return s == Side::Buy ? "BUY" : "SELL"; }

constexpr std::string_view to_string(OrderStatus s) noexcept {
  switch (s) {
    case OrderStatus::Resting: return "RESTING";
    case OrderStatus::PartiallyFilled: return "PARTIALLY_FILLED";
    case OrderStatus::Filled: return "FILLED";
    case OrderStatus::Cancelled: return "CANCELLED";
    case OrderStatus::Rejected: return "REJECTED";
  }
  return "?";
}

}  // namespace me
