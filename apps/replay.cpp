// Replays an event file through the book and prints trades and the final book.
//
//   me_replay <events.csv> [--quiet] [--depth N]
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "me/event_stream.hpp"

using namespace me;

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: " << argv[0] << " <events.csv> [--quiet] [--depth N]\n";
    return 2;
  }
  bool quiet = false;
  std::size_t depth = 5;
  for (int i = 2; i < argc; ++i) {
    if (std::strcmp(argv[i], "--quiet") == 0) {
      quiet = true;
    } else if (std::strcmp(argv[i], "--depth") == 0 && i + 1 < argc) {
      depth = std::strtoull(argv[++i], nullptr, 10);
    }
  }

  std::vector<Event> events;
  try {
    events = load_events(argv[1]);
  } catch (const std::exception& ex) {
    std::cerr << "error: " << ex.what() << "\n";
    return 1;
  }

  OrderBook book(events.size());
  std::vector<Trade> trades;
  std::size_t accepted = 0;
  Quantity volume = 0;
  for (const auto& e : events) {
    const std::size_t before = trades.size();
    if (apply(book, e, trades)) ++accepted;
    for (std::size_t i = before; i < trades.size(); ++i) {
      const Trade& t = trades[i];
      volume += t.quantity;
      if (!quiet) {
        std::cout << "TRADE," << t.trade_seq << "," << t.taker_id << "," << t.maker_id << ","
                  << to_string(t.taker_side) << "," << t.price << "," << t.quantity << "\n";
      }
    }
  }

  std::cout << "events=" << events.size() << " accepted=" << accepted
            << " trades=" << trades.size() << " volume=" << volume
            << " resting_orders=" << book.order_count() << "\n";
  std::cout << "Top " << depth << " levels:\n" << book.snapshot(depth).to_string();
  return 0;
}
