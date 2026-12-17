// Minimal walkthrough of the OrderBook API. Run: ./build/me_example
#include <iostream>
#include <vector>

#include "me/order_book.hpp"

using namespace me;

namespace {
void print_trades(const std::vector<Trade>& trades) {
  for (const auto& t : trades) {
    std::cout << "  TRADE #" << t.trade_seq << ": taker " << t.taker_id << " ("
              << to_string(t.taker_side) << ") x maker " << t.maker_id << "  " << t.quantity
              << " @ " << t.price << "\n";
  }
}
}  // namespace

int main() {
  OrderBook book;
  std::vector<Trade> trades;

  // Build a small book. Prices are in ticks (e.g. 10050 = $100.50 with $0.01 ticks).
  book.submit({1, Side::Sell, OrderType::Limit, 10050, 100}, trades);
  book.submit({2, Side::Sell, OrderType::Limit, 10050, 50}, trades);  // same price, later
  book.submit({3, Side::Sell, OrderType::Limit, 10060, 200}, trades);
  book.submit({4, Side::Buy, OrderType::Limit, 10040, 300}, trades);

  std::cout << "Initial book:\n" << book.snapshot().to_string() << "\n";

  // Aggressive buy limit for 120 @ 10055: fills 100 from order 1 (oldest at
  // best price), then 20 from order 2. Nothing at 10060 is eligible.
  std::cout << "BUY 120 @ 10055 (limit):\n";
  auto r = book.submit({5, Side::Buy, OrderType::Limit, 10055, 120}, trades);
  print_trades(trades);
  std::cout << "  status=" << to_string(r.status) << " filled=" << r.filled << "\n\n";
  trades.clear();

  // Market sell for 500: sweeps the 300 bid; the remaining 200 is cancelled.
  std::cout << "SELL 500 (market):\n";
  r = book.submit({6, Side::Sell, OrderType::Market, 0, 500}, trades);
  print_trades(trades);
  std::cout << "  status=" << to_string(r.status) << " filled=" << r.filled
            << " cancelled=" << r.remaining << "\n\n";
  trades.clear();

  std::cout << "cancel(3) -> " << std::boolalpha << book.cancel(3) << "\n";
  std::cout << "cancel(3) again -> " << book.cancel(3) << "\n\n";

  std::cout << "Final book:\n" << book.snapshot().to_string();
  return 0;
}
