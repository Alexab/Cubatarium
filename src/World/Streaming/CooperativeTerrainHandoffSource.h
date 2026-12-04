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
  const void *streaming{},*world{},*streamer{},*manager{},*operation{};
  std::weak_ptr<const uint64_t> clock;
  TerrainIngressSource ingress;
  TerrainColumnAdmissionSource admission;
  CooperativeTerrainInputSource input;
  CooperativeTerrainDirectSource direct;
  CooperativeTerrainWorkerSource worker;
  UChunkLoadScheduler::GenerationOwnerSource generation;
  TerrainIoInstallSource io;
  unsigned covered{};
  bool cooperative{},generation_enabled{},io_owner{},callbacks_known{},blocks_streaming{},entry_session{},entry_gate{};
  bool Complete() const noexcept
  {
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    if(!streaming||!world||!streamer||!manager||clock.expired()||covered!=63||!callbacks_known||
       !ingress.Complete()||ingress.owner!=streamer||ingress.manager!=manager||!same(clock,ingress.clock)||
       !admission.supported||admission.overflow||admission.owner!=streamer||ingress.required.center!=admission.required.center||
       ingress.required.radius!=admission.required.radius||ingress.entry!=admission.entry_reserve||!io_owner||!io.Complete()||
       io.reads.world!=world||!same(clock,io.resident.clock))return false;
    if(cooperative)
    {
      if(!operation||input.owner!=operation||direct.owner!=operation||worker.owner!=operation||
         input.world!=world||direct.world!=world||worker.world!=world||
         !input.Complete()||!direct.Complete()||!worker.Complete()||input.epoch!=direct.epoch||input.epoch!=worker.epoch||
         !same(clock,input.clock)||!same(clock,direct.clock)||!same(clock,worker.clock))return false;
    }
    else if(operation||blocks_streaming)return false;
    return !generation_enabled||generation.OutputSourcesComplete();
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    uint64_t total{};
    const auto add=[&](std::optional<uint64_t> value){if(!value||*value>UINT64_MAX-total)return false;total+=*value;return true;};
    if(!add(ingress.ColumnsUpper())||!add(uint64_t(admission.ordinary_threshold))||!add(io.IoOwnerColumnsUpper()))return std::nullopt;
    if(cooperative&&(!add(input.InputColumnsUpper())||!add(direct.ColumnsUpper())||!add(worker.OutputColumnsUpper())))return std::nullopt;
    if(generation_enabled&&!add(generation.source.columns_sum))return std::nullopt;
    return total;
  }
};
}
