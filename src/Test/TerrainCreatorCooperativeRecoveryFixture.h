#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainWorkerSourceProbe::RunCreatorRecovery(const std::filesystem::path &)
{
  TerrainPublicEditContext context;context.Init();
  Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual cooperative recovery content");
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C06_complete",false}};
  for(size_t failure_at=1;failure_at<=2;++failure_at)
  {
    UObjectLibrary objects;UWorld world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(world);world.ObjectLibrary=&objects;
    Session op;op.BeginCreate(world,"unused-cooperative-creator-recovery",false);op.InitGenerationGrid(world,true);
    op.AdvanceParallelGeneration(world,1);Wait(op);
    Require(op.ParallelGen->InFlight==2&&op.ParallelGen->Completed.Size()==2&&op.WorkerSources->bank.Read().leased==2,"two actual cooperative physical results before install");
    std::array<glm::ivec3,2> coords;std::array<std::weak_ptr<GenerationColumnSourceLease>,2> leases;std::array<const void*,2> identities;size_t index=0;
    op.ParallelGen->Completed.InspectValues([&](const auto &r){Require(index<2&&r.cooperativeSourceLease,"actual owned source lease");coords[index]=r.coord;leases[index]=r.cooperativeSourceLease;identities[index]=r.cooperativeSourceLease.get();++index;});
    auto &manager=world.BlockWorld.GetChunkManager();size_t calls=0;std::optional<observation::Scope> recovery;
    manager.SetBeforeChunkAllocationFn([&]{if(++calls==failure_at){recovery.emplace(0);throw std::bad_alloc{};}});
    bool refused=false;try{op.AdvanceParallelGeneration(world,1);}catch(const std::bad_alloc &){refused=true;}
    const auto ordinary_requests=observation::Snapshot().attempts;recovery.reset();manager.SetBeforeChunkAllocationFn({});
    const auto expected=3-failure_at;const auto ready=op.ParallelGen->Completed.Size(),physical=op.WorkerSources->bank.Read().leased,inflight=op.ParallelGen->InFlight;
    size_t matches=0;op.ParallelGen->Completed.InspectValues([&](const auto &r){for(size_t i=failure_at-1;i<2;++i)matches+=r.cooperativeSourceLease.get()==identities[i]&&r.coord==coords[i];});
    const bool preserved=ready==expected&&physical==expected&&inflight==expected&&matches==expected;
    Require(refused&&calls==failure_at&&ordinary_requests==0,"real first/second geometry refusal with allocation-free recovery");
    Require(manager.GetResidentTerrainColumnCount()==failure_at-1,"earlier actual successful install remains committed");
    Json row={{"failure_at",failure_at},{"actual_refusal",refused},{"ready_after",ready},{"physical_after",physical},{"inflight_after",inflight},{"expected_retained",expected},{"same_result_identities",matches},{"same_results_preserved",preserved},{"ordinary_recovery_allocations",ordinary_requests},{"earlier_committed",failure_at-1}};
    if(preserved)
    {
      op.AdvanceParallelGeneration(world,1);
      bool data=true,retired=true;for(size_t i=0;i<2;++i){data&=world.BlockWorld.GetBlock(coords[i]*CHUNK_SIZE+glm::ivec3(0,3,0))==9;retired&=leases[i].expired();}
      Require(data&&retired,"same original outputs retry and install exact generated data;newly scheduled successor work is separate");
      row["same_original_outputs_retry"]=true;row["original_leases_retired"]=retired;row["new_successor_inflight"]=op.ParallelGen->InFlight;
    }
    out["cases"].push_back(row);op.Cancel();
  }
  bool all=true;for(const auto &row:out["cases"])all&=row["same_results_preserved"].get<bool>();
  out["status"]=all?"PASS_COOPERATIVE_RESULT_RECOVERY_ONLY_CONTEXT_OPEN":"OBSERVED_COOPERATIVE_SELECTED_RESULT_LOSS";
  return out;
}
}
