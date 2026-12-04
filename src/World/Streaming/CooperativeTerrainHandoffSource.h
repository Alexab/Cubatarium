#pragma once
#include "World/Chunks/TerrainIngressSource.h"
#include "World/Chunks/ChunkLoadScheduler.h"
#include "World/Core/CooperativeTerrainInputSource.h"
#include "World/Core/CooperativeTerrainDirectSource.h"
#include "World/Core/CooperativeTerrainWorkerSource.h"
#include "World/Persistence/TerrainIoInstallSource.h"

namespace cutum
{
// Current startup/entry producer component. Direct edits, physics, records and
// full frame/replacement union associations remain separate required sources.
struct CooperativeTerrainHandoffSource
{
  const void *streaming{},*world{},*streamer{},*manager{},*operation{},*persistence{},*registry{},*populator{};
  std::weak_ptr<const uint64_t> clock;
  std::weak_ptr<const void> registry_lifetime;
  uint64_t frame{},streaming_revision{},operation_revision{},resident_columns{};
  int entry_phase{};
  TerrainIngressSource ingress;
  TerrainColumnAdmissionSource admission;
  CooperativeTerrainInputSource input;
  CooperativeTerrainDirectSource direct;
  CooperativeTerrainWorkerSource worker;
  UChunkLoadScheduler::GenerationOwnerSource generation;
  TerrainIoInstallSource io;
  unsigned covered{};
  bool cooperative{},generation_enabled{},io_owner{},callbacks_known{},blocks_streaming{},entry_session{},entry_gate{};
  bool owned_service{},inactive_empty{},has_worldgen{},streaming_enabled{},streamer_enabled{},fill_allowed{},quiesce_finished{},scheduler_replacement{},world_retirement{};
  bool Complete() const noexcept
  {
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    if(!streaming||!world||!manager||clock.expired()||covered!=127||!owned_service||!persistence||!streaming_revision||
       streaming_revision==UINT64_MAX||operation_revision==UINT64_MAX||frame==UINT64_MAX||(registry&&registry_lifetime.expired())||
       !io_owner||!io.Complete()||io.reads.persistence!=persistence||io.reads.world!=world||!same(clock,io.resident.clock))return false;
    if(cooperative)
    {
      if(!operation||input.owner!=operation||direct.owner!=operation||worker.owner!=operation||
         input.world!=world||direct.world!=world||worker.world!=world||
         !input.Complete()||!direct.Complete()||!worker.Complete()||input.epoch!=direct.epoch||input.epoch!=worker.epoch||
         !same(clock,input.clock)||!same(clock,direct.clock)||!same(clock,worker.clock))return false;
    }
    else if(operation||blocks_streaming)return false;
    if(inactive_empty)
    {
      if(streamer||generation_enabled||populator||has_worldgen||resident_columns||blocks_streaming||io.reads.plans||io.reads.cooldowns||
         io.saves.batches||io.saves.markers||io.saves.receipts)return false;
      if(cooperative&&(input.active||input.InputColumnsUpper()!=0||direct.ColumnsUpper()!=0||worker.OutputColumnsUpper()!=0))return false;
      for(const auto n:io.reads.io.admitted)if(n)return false;
      for(const auto n:io.saves.io.admitted)if(n)return false;
      return true;
    }
    if(!streamer||!registry||!callbacks_known||!ingress.Complete()||ingress.owner!=streamer||ingress.manager!=manager||!same(clock,ingress.clock)||
       !admission.supported||admission.overflow||admission.owner!=streamer||ingress.required.center!=admission.required.center||
       ingress.required.radius!=admission.required.radius||ingress.entry!=admission.entry_reserve)return false;
    return !generation_enabled||generation.OutputSourcesComplete();
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    if(inactive_empty)return 0;
    uint64_t total{};
    const auto add=[&](std::optional<uint64_t> value){if(!value||*value>UINT64_MAX-total)return false;total+=*value;return true;};
    if(!add(ingress.ColumnsUpper())||!add(uint64_t(admission.ordinary_threshold))||!add(io.IoOwnerColumnsUpper()))return std::nullopt;
    if(cooperative&&(!add(input.InputColumnsUpper())||!add(direct.ColumnsUpper())||!add(worker.OutputColumnsUpper())))return std::nullopt;
    if(generation_enabled&&!add(generation.source.columns_sum))return std::nullopt;
    return total;
  }
};
}
