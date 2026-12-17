#include "me/event_stream.hpp"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace me {
namespace {

std::string_view next_field(std::string_view& rest) {
  const auto comma = rest.find(',');
  std::string_view field = rest.substr(0, comma);
  rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
  return field;
}

template <typename T>
T parse_int(std::string_view s, std::size_t line_no) {
  T value{};
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
  if (ec != std::errc{} || ptr != s.data() + s.size()) {
    throw std::runtime_error("line " + std::to_string(line_no) + ": bad integer '" +
                             std::string(s) + "'");
  }
  return value;
}

[[noreturn]] void fail(std::size_t line_no, const std::string& msg) {
  throw std::runtime_error("line " + std::to_string(line_no) + ": " + msg);
}

}  // namespace

std::vector<Event> parse_events(std::istream& in) {
  std::vector<Event> events;
  std::string line;
  std::size_t line_no = 0;
  while (std::getline(in, line)) {
    ++line_no;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;

    std::string_view rest = line;
    const std::string_view kind = next_field(rest);
    Event e;
    if (kind == "C") {
      e.kind = Event::Kind::Cancel;
      e.order.id = parse_int<OrderId>(next_field(rest), line_no);
    } else if (kind == "A") {
      e.kind = Event::Kind::Add;
      e.order.id = parse_int<OrderId>(next_field(rest), line_no);
      const auto side = next_field(rest);
      if (side == "B") {
        e.order.side = Side::Buy;
      } else if (side == "S") {
        e.order.side = Side::Sell;
      } else {
        fail(line_no, "side must be B or S");
      }
      const auto type = next_field(rest);
      if (type == "L") {
        e.order.type = OrderType::Limit;
      } else if (type == "M") {
        e.order.type = OrderType::Market;
      } else {
        fail(line_no, "type must be L or M");
      }
      e.order.price = parse_int<Price>(next_field(rest), line_no);
      e.order.quantity = parse_int<Quantity>(next_field(rest), line_no);
    } else {
      fail(line_no, "unknown event kind '" + std::string(kind) + "'");
    }
    if (!rest.empty()) fail(line_no, "too many fields");
    events.push_back(e);
  }
  return events;
}

std::vector<Event> load_events(const std::string& path) {
  std::ifstream in(path);
  if (!in) throw std::runtime_error("cannot open " + path);
  return parse_events(in);
}

}  // namespace me
