#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <unordered_set>
#include <vector>

namespace cutum
{
// The default JSON object parser keeps the last value of a repeated key.
// A repeated version, column boundary or block ID is ambiguous in a save.
template<class Input>
nlohmann::json ParseWorldMetadata(Input &source)
{
  using json = nlohmann::json;
  std::vector<std::unordered_set<std::string>> keys;
  bool duplicate = false;
  auto body = json::parse(source, [&](int, json::parse_event_t event, json &value) {
    if (event == json::parse_event_t::object_start)
      keys.emplace_back();
    else if (event == json::parse_event_t::object_end)
      keys.pop_back();
    else if (event == json::parse_event_t::key)
      duplicate |= !keys.back().insert(value.get<std::string>()).second;
    return true;
  }, false);
  return duplicate || !body.is_object() ? json() : std::move(body);
}
} // namespace cutum
