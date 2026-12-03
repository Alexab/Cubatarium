#pragma once
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace cutum::chunk_dirty_storage_owner_fixture
{
inline int Run(const char *path)
{
  if(std::filesystem::exists(path))return 2;
  using Json=nlohmann::json;Json report={{"schema","chunk-dirty-storage-owner-p1.v1"},
    {"global_cardinality_qualified",false}};int code=1;
  const auto require=[](bool value,const char *message){if(!value){observation::State.fail_after=SIZE_MAX;throw std::runtime_error(message);}};
  try
  {
    // World and all unrelated owners predate this epoch. Only the actual
    // cache's Dirty reserve requests are new, and are checked independently.
    auto world=std::make_unique<UWorld>(nullptr,nullptr);auto &cache=world->GetMeshService().GetCache();
    const auto before=cache.GetDirtyStorageSourceSnapshot();
    require(before.Complete()&&!cache.GetDirtyCount(),"actual empty cache Dirty source");
    ChunkDirtyStorageSource after;size_t observed{},new_buffers{},replaced_buffers{};bool queries{};
    {observation::Scope epoch;cache.ReserveDirtyCapacity(4096);after=cache.GetDirtyStorageSourceSnapshot();
      observed=observation::State.live;
      for(size_t i=0;i<after.Count;++i)
      {
        require(!after.cells[i].elements&&!before.cells[i].elements,"reserve leaves logical demand empty");
        if(after.cells[i].capacity!=before.cells[i].capacity)
        {new_buffers+=after.cells[i].buffer_requested;replaced_buffers+=before.cells[i].buffer_requested;}
      }
      const auto attempts=observation::State.attempts,refusals=observation::State.refusals;
      observation::State.fail_after=attempts;
      const auto repeated=cache.GetDirtyStorageSourceSnapshot();
      queries=repeated.Complete()&&repeated.owner==after.owner&&repeated.heap.requested==after.heap.requested&&
        observation::State.attempts==attempts&&observation::State.refusals==refusals;
      observation::State.fail_after=SIZE_MAX;
      require(after.Complete()&&after.owner==before.owner&&queries&&!cache.GetDirtyCount()&&
        observed==new_buffers&&new_buffers>replaced_buffers&&
        after.heap.requested==before.heap.requested-replaced_buffers+new_buffers,
        "actual cache retained Dirty source equals independent reserve requests");}
    world.reset();require(!observation::State.live&&!observation::State.blocks,"actual world destruction retires new Dirty buffers0");
    report.update({{"status","PASS_SCOPED_ACTUAL_CACHE_DIRTY_BRIDGE"},{"failures",0},
      {"cells",after.Count},{"present",after.present},{"before",before.heap.requested},{"after",after.heap.requested},
      {"ordinary_new_buffers",observed},{"replaced_old_buffers",replaced_buffers},
      {"no_demand",true},{"metadata_requests",0},{"retired",true}});code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report.update({{"status","FAIL"},{"failures",1},{"exception",error.what()}});}
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return out?code:2;
}
}
