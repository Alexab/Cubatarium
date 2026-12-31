#pragma once
#include "WorldGen/Core/WorldGenWriteExtent.h"
#include <glm/glm.hpp>
#include <limits>
#include <optional>

namespace cutum
{
// Declared before output writes from the actual configured worker pipeline.
// A producer bound, not a census of the generated buffer. Unknown is explicit.
struct GenerationColumnWriteSource
{
  int min_x{},max_x{-1},min_z{},max_z{-1};
  uint64_t columns_upper{};
  bool declared{},violated{},overflow{};
  bool Supported() const noexcept {return declared&&!violated&&!overflow&&columns_upper!=0;}
  static GenerationColumnWriteSource From(glm::ivec3 owner,const std::optional<WorldGenWriteExtent> &extent) noexcept
  {
    GenerationColumnWriteSource out;if(!extent)return out;const auto &e=*extent;
    const int64_t minimum=(std::numeric_limits<int>::min)(),maximum=(std::numeric_limits<int>::max)();
    if(e.min_x>0||e.max_x<0||e.min_z>0||e.max_z<0||e.min_x<minimum||e.min_z<minimum||e.max_x>maximum||e.max_z>maximum)
    {out.overflow=true;return out;}
    const int64_t x=int64_t(owner.x)*CHUNK_SIZE,z=int64_t(owner.z)*CHUNK_SIZE;
    const int64_t x0=x+e.min_x,x1=x+CHUNK_SIZE-1+e.max_x,z0=z+e.min_z,z1=z+CHUNK_SIZE-1+e.max_z;
    if(x0<minimum||x1>maximum||z0<minimum||z1>maximum){out.overflow=true;return out;}
    const auto column=[](int64_t value){return value/CHUNK_SIZE-(value%CHUNK_SIZE<0?1:0);};
    out.min_x=static_cast<int>(column(x0));out.max_x=static_cast<int>(column(x1));
    out.min_z=static_cast<int>(column(z0));out.max_z=static_cast<int>(column(z1));
    const uint64_t width=uint64_t(int64_t(out.max_x)-out.min_x+1),height=uint64_t(int64_t(out.max_z)-out.min_z+1);
    if(width>SIZE_MAX/height){out.overflow=true;return out;}
    out.columns_upper=width*height;out.declared=true;return out;
  }
  bool Contains(glm::ivec3 column) const noexcept
  {return column.x>=min_x&&column.x<=max_x&&column.z>=min_z&&column.z<=max_z;}
  void ObserveColumn(glm::ivec3 column) noexcept {if(declared&&!Contains(column))violated=true;}
};
}
