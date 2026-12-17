#pragma once
#include "World/Core/CooperativeTerrainBounds.h"
#include <memory>

namespace cutum
{
// Borrowed, same-call operation input facts. Generated outputs and a live
// resident-column bound require the later cooperative output/handoff source.
struct CooperativeTerrainInputSource
{
  const void *owner{}, *world{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t epoch{}, predecessor_revision{}, predecessor_columns{};
  uint64_t legacy_candidates{}, candidate_paths{}, candidate_index{};
  TerrainColumnRectangle spatial;
  uint64_t spatial_rows{}, spatial_index{}, spatial_async_rows{}, spatial_visited{};
  unsigned covered{};
  int kind{}, phase{};
  bool initialized{}, active{}, world_bound{}, legacy_known{}, spatial_known{}, spatial_plan{};

  bool Complete() const noexcept
  {
    if(!owner || !world || clock.expired() || !world_bound || covered!=7 ||
       !legacy_known || !spatial_known || candidate_index>candidate_paths ||
       candidate_paths>legacy_candidates || spatial_index>spatial_rows ||
       spatial_async_rows>spatial_rows || spatial_visited>spatial_rows)return false;
    const auto count=spatial.CheckedCount();
    if(!count || spatial_rows>*count || (!spatial_plan && *count))return false;
    if(initialized)return epoch!=0;
    return !active && !epoch && !predecessor_columns && !legacy_candidates && !*count;
  }
  std::optional<uint64_t> InputColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    const auto count=*spatial.CheckedCount();
    if(legacy_candidates>UINT64_MAX-predecessor_columns)return std::nullopt;
    const auto prefix=predecessor_columns+legacy_candidates;
    if(count>UINT64_MAX-prefix)return std::nullopt;
    return prefix+count;
  }
};
}
