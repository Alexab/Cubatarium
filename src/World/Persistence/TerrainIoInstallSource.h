#pragma once
#include "World/IO/TerrainSliceInstallDomain.h"
#include "World/Persistence/TerrainReadAdmissionSource.h"
#include "World/Persistence/TerrainSaveAdmissionSource.h"
#include "World/Chunks/TerrainResidencySource.h"

namespace cutum
{
// IO producer obligations overlap resident terrain. These are not a complete
// resident/global N and must not be added as observed resident payload copies.
struct TerrainIoInstallSource
{
  TerrainReadAdmissionSource reads;
  TerrainSaveAdmissionSource saves;
  TerrainResidencySource resident;
  TerrainSliceInstallDomain install;
  bool Complete() const noexcept
  {
    if(!reads.Complete() || !saves.Complete() || !resident.Complete() || !install.Complete() ||
       reads.persistence!=saves.persistence || reads.world!=saves.world ||
       reads.storage_identity!=saves.storage_identity || reads.folder_revision!=saves.folder_revision ||
       reads.io_enabled!=saves.io_enabled || (reads.io_enabled && reads.io.io!=saves.io.io))return false;
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    return same(reads.world_identity,saves.world_identity)&&same(reads.world_identity,resident.clock);
  }
  std::optional<size_t> PartialInstallColumnsUpper() const noexcept
  {return Complete()?TerrainSliceInstallDomain::Columns(reads.plan_limit,std::max(install.decoded_columns,install.absent_columns)):std::nullopt;}
  std::optional<size_t> PhysicalReadColumnsUpper() const noexcept
  {return Complete()?TerrainSliceInstallDomain::Columns(reads.io_enabled?reads.io.limits[0]:0,std::max(install.decoded_columns,install.absent_columns)):std::nullopt;}
  std::optional<size_t> IoOwnerColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    const auto read=reads.ReadObligationsUpper(),save=saves.SaveObligationsUpper();
    if(!read || !save)return std::nullopt;
    const auto columns=TerrainSliceInstallDomain::Columns(*read,std::max(install.decoded_columns,install.absent_columns));
    if(!columns || *save>SIZE_MAX-*columns)return std::nullopt;
    return *columns+*save;
  }
  // The actual coarse retirement guard reads these three indexed owners.
  // Other IO output/receipt contributions retain their separate N11 bounds.
  std::optional<size_t> CoarseGuardColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    if(!reads.io_enabled)return size_t{0};
    if(saves.batch_limit>SIZE_MAX-reads.plan_limit)return std::nullopt;
    const auto combined=reads.plan_limit+saves.batch_limit;
    if(saves.marker_limit>SIZE_MAX-combined)return std::nullopt;
    return combined+saves.marker_limit;
  }
};
}
