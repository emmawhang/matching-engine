#pragma once
// Order event streams: the text format produced by tools/gen_orders.py and
// consumed by the replay tool and the benchmark.
//
// Format (one event per line, '#' starts a comment line):
//   A,<id>,<B|S>,<L|M>,<price_ticks>,<qty>    add (limit or market) order
//   C,<id>                                    cancel order
//
// Parsing happens once, up front, so the benchmark measures matching only.

#include <istream>
#include <string>
#include <vector>

#include "me/order_book.hpp"
#include "me/types.hpp"

namespace me {

struct Event {
  enum class Kind : std::uint8_t { Add, Cancel };
  Kind kind{Kind::Add};
  OrderRequest order;  // for Cancel only order.id is meaningful
};

// Throws std::runtime_error with the line number on malformed input.
std::vector<Event> parse_events(std::istream& in);
std::vector<Event> load_events(const std::string& path);

// Applies one event to the book. Returns true if the event was accepted
// (add not rejected / cancel found).
inline bool apply(OrderBook& book, const Event& e, std::vector<Trade>& trades) {
  if (e.kind == Event::Kind::Cancel) return book.cancel(e.order.id);
  return book.submit(e.order, trades).status != OrderStatus::Rejected;
}

}  // namespace me
