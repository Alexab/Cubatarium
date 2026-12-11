#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <glm/glm.hpp>

namespace cutum
{
// Exact horizontal keys retained by the existing Chebyshev interest guard.
// This is one producer domain,not the union of all record owners.
struct ColumnInterestDomain
{
  int64_t min_x{},max_x{},min_z{},max_z{};
  static ColumnInterestDomain Read(glm::ivec3 focus,int radius) noexcept
  {
    static_assert(std::numeric_limits<int>::digits==31);
    const int64_t r=std::max(0,radius);
    const int64_t low=(std::numeric_limits<int>::min)(),high=(std::numeric_limits<int>::max)();
    return {std::max(low,int64_t(focus.x)-r),std::min(high,int64_t(focus.x)+r),
            std::max(low,int64_t(focus.z)-r),std::min(high,int64_t(focus.z)+r)};
  }
  bool Contains(glm::ivec2 column) const noexcept
  {return column.x>=min_x&&column.x<=max_x&&column.y>=min_z&&column.y<=max_z;}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    const int64_t low=(std::numeric_limits<int>::min)(),high=(std::numeric_limits<int>::max)();
    if(min_x<low||min_z<low||max_x>high||max_z>high||min_x>max_x||min_z>max_z)return std::nullopt;
    const uint64_t x=uint64_t(max_x-min_x)+1,z=uint64_t(max_z-min_z)+1;
    if(x>UINT64_MAX/z)return std::nullopt;
    return x*z;
  }
};
}
