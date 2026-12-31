#pragma once
#include "World/Streaming/CooperativeTerrainHandoffSource.h"
#include "World/Chunks/TerrainCreationSource.h"
#include "World/Core/CooperativeTerrainGenerationPlanSource.h"

namespace cutum
{
// Borrowed same-call world terrain certificate. Every summand is an actual
// admitted/retained source;overlap is conservative,never a live census cap.
struct TerrainAdmittedUnionSource
{
  CooperativeTerrainHandoffSource handoff;
  TerrainAdmittedColumnSource retained;
  CooperativeTerrainGenerationPlanSource grid;
  GenerationColumnSourceBank::AdmittedSummary scheduler,cooperative;
  unsigned covered{};
  bool bound{};
  std::optional<std::array<uint64_t,6>> Components() const noexcept
  {
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    if(!bound||covered!=63||!handoff.Complete()||retained.creation.manager!=handoff.manager||
       !same(retained.creation.clock,handoff.clock))return std::nullopt;
    const auto r=retained.ColumnsUpper(),h=handoff.ColumnsUpper();if(!r||!h)return std::nullopt;
    std::array<uint64_t,6> parts{*r,*h,handoff.inactive_empty?0:(handoff.admission.entry_reserve?handoff.admission.required_columns:0),0,0,0};
    if(handoff.cooperative)
    {
      const auto g=grid.InputColumnsUpper();
      if(!g||grid.owner!=handoff.operation||grid.world!=handoff.world||!same(grid.clock,handoff.clock)||
         grid.epoch!=handoff.input.epoch||grid.frame!=handoff.frame||grid.manager_revision!=retained.creation.input_revision)return std::nullopt;
      parts[3]=*g;
      if(handoff.worker.initialized)
      {
        const auto root=handoff.worker.root.lock();if(!root)return std::nullopt;
        if(cooperative.owner)
        {
          if(cooperative.owner!=&root->bank||cooperative.revision!=handoff.worker.outputs.revision||
             cooperative.leased!=handoff.worker.outputs.leased)return std::nullopt;
        }
        if(handoff.worker.outputs.leased)
        {
          const auto q=cooperative.ColumnsUpper();
          if(!q||!same(cooperative.environment.registry,handoff.registry_lifetime))return std::nullopt;
          parts[5]=*q;
          if(*g&&!cooperative.environment.Same(grid.capture.environment))return std::nullopt;
        }
        else if(cooperative.leased||cooperative.columns)return std::nullopt;
      }
      else if(!cooperative.Same({}))return std::nullopt;
    }
    else if(grid.owner||grid.world||!cooperative.Same({}))return std::nullopt;
    if(handoff.generation_enabled)
    {
      const auto q=scheduler.ColumnsUpper();
      if(!q||scheduler.leased!=handoff.generation.source.leased||scheduler.revision!=handoff.generation.source.revision||
         !same(scheduler.environment.registry,handoff.registry_lifetime))return std::nullopt;
      parts[4]=*q;
      if(parts[3]&&!scheduler.environment.Same(grid.capture.environment))return std::nullopt;
      if(cooperative.leased&&!scheduler.environment.Same(cooperative.environment))return std::nullopt;
    }
    else if(!scheduler.Same({}))return std::nullopt;
    return parts;
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    const auto parts=Components();if(!parts)return std::nullopt;
    uint64_t sum=0;for(auto n:*parts){if(n>=UINT64_MAX-sum)return std::nullopt;sum+=n;}return sum;
  }
};
}
