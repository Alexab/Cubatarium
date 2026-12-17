#pragma once
#include "World/Core/CooperativeTerrainBounds.h"
#include "World/Chunks/GenerationColumnSourcePublication.h"
#include "Core/Jobs/JobThreadBudget.h"

namespace cutum
{
struct CooperativeTerrainWorkerSource
{
  const void *owner{},*world{};
  std::weak_ptr<const uint64_t> clock;
  std::weak_ptr<GenerationResultSourceOwner> root;
  GenerationColumnSourceBank::Summary outputs;
  TerrainColumnRectangle installed;
  uint64_t epoch{},install_revision{};
  size_t physical_limit{},workers{},pending{},active{},ready{},inflight{},queue_rows{},queue_index{};
  unsigned covered{};
  int kind{},phase{};
  bool initialized{},operation_initialized{},active_operation{},world_bound{},installed_known{},pool_initialized{};
  bool Complete() const noexcept
  {
    if(!owner || !world || clock.expired() || !world_bound || covered!=15 || !installed_known ||
       physical_limit!=GenerationColumnSourceBank::Capacity || outputs.overflow || outputs.leased>physical_limit ||
       outputs.known>outputs.leased || outputs.preparing>outputs.leased || outputs.unknown>outputs.leased || outputs.empty>outputs.leased ||
       outputs.known+outputs.preparing+outputs.unknown+outputs.empty!=outputs.leased ||
       ready>physical_limit || pending>physical_limit || active>physical_limit || inflight>physical_limit || queue_index>queue_rows)return false;
    if(initialized && root.expired())return false;
    if(!initialized && (outputs.leased || outputs.revision || pool_initialized))return false;
    if(pool_initialized && (!workers || workers>kMaxWorkersPerPool))return false;
    if(!operation_initialized && (active_operation || epoch || initialized))return false;
    if(operation_initialized && !epoch)return false;
    return bool(installed.CheckedCount());
  }
  std::optional<uint64_t> OutputColumnsUpper() const noexcept
  {
    if(!Complete() || outputs.unknown)return std::nullopt;
    const auto count=*installed.CheckedCount();
    if(outputs.columns_sum>UINT64_MAX-count)return std::nullopt;
    return count+outputs.columns_sum;
  }
  // Unlike the current-output observation above, a future admitted-output
  // bound cannot treat queued jobs without a declaration as known zero.
  // Unscheduled grid inputs retain their separate producer-domain obligation.
  std::optional<uint64_t> DeclaredOutputColumnsUpper() const noexcept
  {
    if(outputs.preparing)return std::nullopt;
    return OutputColumnsUpper();
  }
};
}
