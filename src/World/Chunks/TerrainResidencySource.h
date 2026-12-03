#pragma once
#include "World/Streaming/RequiredWorldDomain.h"
#include <array>
#include <limits>
#include <memory>

namespace cutum
{
enum class TerrainResidencyCell : size_t
{ GeometryChunks,LoadedAirSlices,DecodedSlices,TerrainColumns,GeometryColumns,LightFields,FreeList,Count };

// Current owner facts, not a producer upper bound. No payload traversal or
// strong terrain/field/clock lease. The existing clock distinguishes managers
// and mutations; consumers must validate against the current manager.
struct TerrainResidencySource
{
  static constexpr size_t Count=static_cast<size_t>(TerrainResidencyCell::Count);
  static constexpr uint32_t All=(uint32_t{1}<<Count)-1;
  const void *owner{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t revision{};
  std::array<size_t,Count> counts{};
  uint32_t covered{};bool supported{true};
  bool Complete() const noexcept {return supported&&owner&&covered==All&&!clock.expired();}
  size_t Get(TerrainResidencyCell cell) const noexcept {return counts[static_cast<size_t>(cell)];}
  void Add(TerrainResidencyCell cell,size_t value) noexcept
  {
    const auto index=static_cast<size_t>(cell);
    if(index>=Count||(covered&(uint32_t{1}<<index))){supported=false;return;}
    counts[index]=value;covered|=uint32_t{1}<<index;
  }
};

// The ordinary admission threshold is used by the real streamer. It is not a
// bound on pre-existing terrain, required-entry writes, or whole-result output.
struct TerrainColumnAdmissionSource
{
  const void *owner{};
  int keep_radius{},unload_margin{};RequiredDataLease required;
  bool entry_reserve{},supported{},overflow{};
  size_t keep_columns{},required_columns{},ordinary_threshold{};

  static TerrainColumnAdmissionSource Read(const void *owner,int keep,int margin,
                                          RequiredDataLease required,bool entry) noexcept
  {
    TerrainColumnAdmissionSource out;out.owner=owner;out.keep_radius=keep;out.unload_margin=margin;
    out.required=required;out.entry_reserve=entry;out.supported=owner&&keep>=0&&margin>=0;
    const auto maximum=(std::numeric_limits<size_t>::max)();
    if(!out.supported){out.ordinary_threshold=maximum;return out;}
    const auto square=[&](uint64_t radius) -> size_t {
      const uint64_t side=2*radius+1;
      if(side>maximum/side){out.overflow=true;out.supported=false;return maximum;}
      return static_cast<size_t>(side*side);
    };
    out.keep_columns=square(uint64_t(keep)+uint64_t(margin)+1);
    out.required_columns=required.radius>=0?square(static_cast<uint64_t>(required.radius)):0;
    if(out.required_columns>maximum-out.keep_columns)
    {out.overflow=true;out.supported=false;out.ordinary_threshold=maximum;}
    else out.ordinary_threshold=out.keep_columns+out.required_columns;
    return out;
  }
  bool Same(const TerrainColumnAdmissionSource &other) const noexcept
  {
    return owner==other.owner&&keep_radius==other.keep_radius&&unload_margin==other.unload_margin&&
      required.center==other.required.center&&required.radius==other.required.radius&&entry_reserve==other.entry_reserve&&
      supported==other.supported&&overflow==other.overflow&&keep_columns==other.keep_columns&&
      required_columns==other.required_columns&&ordinary_threshold==other.ordinary_threshold;
  }
};
}
