#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace cutum
{
// The validated disk installer addresses exactly one target chunk. Generic
// generation buffers and unvalidated fast-path buffers are outside this source.
struct TerrainSliceInstallDomain
{
  size_t decoded_columns{},absent_columns{};
  unsigned covered{};
  static TerrainSliceInstallDomain Read() noexcept
  {
    TerrainSliceInstallDomain out;
    out.decoded_columns=1;out.covered|=1; // Actual validated decoded-slice install source.
    out.absent_columns=1;out.covered|=2;
    return out;
  }
  bool Complete() const noexcept
  {return covered==3 && decoded_columns==1 && absent_columns==1;}
  bool Same(const TerrainSliceInstallDomain &other) const noexcept
  {return covered==other.covered && decoded_columns==other.decoded_columns && absent_columns==other.absent_columns;}
  static bool Addressable(glm::ivec3 coord,int chunk_size) noexcept
  {
    if(chunk_size<=0)return false;
    for(int i=0;i<3;++i)
    {
      const auto begin=int64_t(coord[i])*chunk_size,end=begin+chunk_size-1;
      if(begin<(std::numeric_limits<int>::min)() || end>(std::numeric_limits<int>::max)())return false;
    }
    return true;
  }
  static std::optional<size_t> Columns(size_t owners,size_t footprint) noexcept
  {
    if(!footprint || owners>SIZE_MAX/footprint)return std::nullopt;
    return owners*footprint;
  }
};

// Borrowed only for immediate inspection. Existing private codec validation is
// the authority; later public buffer writes invalidate it. No new frame fields.
struct TerrainSliceWriteSource
{
  const void *buffer{};
  glm::ivec3 coord{0};
  TerrainSliceInstallDomain domain;
  bool validated{},addressable{};
  bool Complete() const noexcept {return buffer && validated && addressable && domain.Complete();}
};
}
