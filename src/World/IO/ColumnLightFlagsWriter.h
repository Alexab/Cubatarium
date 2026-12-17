#pragma once

#include <array>
#include <charconv>
#include <limits>
#include <ostream>
#include <string_view>

namespace cutum
{
inline constexpr size_t kFlagRowBufferBytes = 32;

template<class Columns>
void StreamColumnLightFlags(std::ostream &file, const Columns &columns,
                            std::string_view escaped_signature,
                            std::array<char, kFlagRowBufferBytes> &row)
{
  static_assert(2 * (std::numeric_limits<int>::digits10 + 2) + 4 <= kFlagRowBufferBytes);
  char *const limit = row.data() + row.size();
  file << R"({"complete":[)";
  bool first = true;
  for (const auto &column : columns)
  {
    if (!file)
      return;
    auto *end = row.data();
    if (!first)
      *end++ = ',';
    first = false;
    *end++ = '[';
    end = std::to_chars(end, limit, column.x).ptr;
    *end++ = ',';
    end = std::to_chars(end, limit, column.y).ptr;
    *end++ = ']';
    file.write(row.data(), static_cast<std::streamsize>(end - row.data()));
  }
  file << R"(],"format_version":2,"light_signature":)" << escaped_signature << '}';
}
} // namespace cutum
