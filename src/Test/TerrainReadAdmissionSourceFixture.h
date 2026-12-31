#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "World/Core/World.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "Test/OrdinaryNewObservation.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum
{
struct TerrainReadAdmissionSourceProbe
{
  using Json=nlohmann::json;
  using Clock=std::chrono::steady_clock;
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static UAsyncChunkIO &ActualIo(UWorld &world) { return *world.Persistence->AsyncChunkIo; }
  static const auto &PendingOwner(const UWorld &world,glm::ivec3 ground)
  {return world.Persistence->PendingAsyncColumnLoadSlices.at(ground);}
  static size_t PendingOwnerCount(const UWorld &world)
  {return world.Persistence->PendingAsyncColumnLoadSlices.size();}
  static size_t PendingRestoreCount(const UWorld &world)
  {return world.Persistence->PendingSectionLightRestores.Size();}
  static bool PrioritizeMetadataRelight(UWorld &world,glm::ivec3 center,int radius)
  {return world.Persistence->GetRelightQueue().PrioritizeNearestTerrainColumnRelight(world,center,radius,96,true);}
  struct Gate {
    std::atomic<size_t> entered{0};std::atomic<bool> release{false};
    void Run(){++entered;const auto end=Clock::now()+std::chrono::seconds(15);
      while(!release.load()&&Clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  };
  struct Resume {Gate &gate;~Resume(){gate.release.store(true);}};
  static void Park(UAsyncChunkIO &io,Gate &gate)
  {
    size_t count=0;
    const auto park=[&](UJobThreadPool &pool){for(size_t i=0;i<pool.GetWorkerCount();++i)pool.Enqueue([&gate]{gate.Run();});count+=pool.GetWorkerCount();};
    park(io.LoadPool);if(io.BackgroundIoPool)park(*io.BackgroundIoPool);park(io.ColumnLightFlagsPool);
    const auto end=Clock::now()+std::chrono::seconds(5);
    while(gate.entered.load()!=count&&Clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Require(gate.entered.load()==count,"actual IO workers parked for allocation-free metadata query");
  }
  static void Configure(UWorld &world,const std::filesystem::path &root)
  {
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    world.BlockWorld.SetFluidDefinitions(defs.get());world.ProceduralTemplate.MinHeight=-64;world.ProceduralTemplate.MaxHeight=-49;
    world.ProceduralTemplate.AsyncChunkIo=true;world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    Require(std::filesystem::create_directories(root),"fresh owned read-plan fixture folder");
    world.Persistence->SetWorldFolderPath(root.string());world.Persistence->EnsureChunkIoInitialized();
    Require(world.Persistence->AsyncChunkIo->WaitIdleFor(std::chrono::seconds(5)),"initial fixture index warmup completes");
  }
  static void BadFrame(UWorld &world,glm::ivec3 ground)
  {
    auto &storage=*world.Persistence->ChunkStorage;const glm::ivec3 coord(ground.x,-4,ground.z);UChunk chunk(coord);
    Require(storage.SaveChunk(coord,chunk,world.Persistence->WorldFolderPath,*world.BlockRegistry),"save owned binary frame before controlled read failure");
    const auto path=storage.ChunkFilePath(world.Persistence->WorldFolderPath,coord,ChunkDiskFormat::Binary);
    std::ofstream out(path,std::ios::binary|std::ios::trunc);out.put('X');out.close();Require(out.good(),"controlled invalid frame belongs only to fixture");
  }
  static Json ReadBacking(const UWorldPersistence &p)
  {
    StlSourceStorage plans, delays, slices, air, tokens, total;
    size_t attempts, owners = 0;
    {
      const auto before = observation::ThreadAttempts;
      plans.Hash(p.PendingAsyncColumnLoadSlices);
      delays.Hash(p.FailedColumnRetryAfter);
      for (const auto &[coord, state] : p.PendingAsyncColumnLoadSlices)
      {
        slices.Hash(state.consumed_slices);
        state.installed_terrain.AddBackingStorage(air);
        if (state.cancellation)
        {
          ++owners;
          tokens.SharedObject<std::atomic<bool>>();
        }
      }
      for (auto part : {plans.bytes, delays.bytes, slices.bytes, air.bytes})
      {
        if (!part.supported || part.overflow) total.bytes.supported = false;
        total.Add(part.requested);
      }
      attempts = observation::ThreadAttempts - before;
    }
    Require(!attempts && total.bytes.supported && tokens.bytes.supported &&
            owners == p.PendingAsyncColumnLoadSlices.size(), "passive plan accounting with cancellation owners");
    return {{"plans",plans.bytes.requested},{"delays",delays.bytes.requested},
            {"slices",slices.bytes.requested},{"air",air.bytes.requested},
            {"exclusive",total.bytes.requested},{"attempts",attempts},
            {"shared_cancellation",tokens.bytes.requested},{"owners",owners}};
  }
  static Json View(const UWorldPersistence &p,const UWorld &world)
  {
    const auto s=p.ReadTerrainReadAdmissionSource(world);Require(s.Complete()&&p.IsTerrainReadAdmissionSourceBound(world,s),"actual read source bound to world and producer");
    return {{"backing",ReadBacking(p)},{"plans",s.plans},{"cooldowns",s.cooldowns},{"plan_limit",s.plan_limit},{"owner_limit",s.owner_limit},
      {"covered",s.covered},{"io_enabled",s.io_enabled},{"read_obligations_upper",*s.ReadObligationsUpper()},
      {"physical_loads",s.io_enabled?s.io.admitted[0]:0}};
  }
  static Json Run(const std::filesystem::path &report)
  {
    UWorld boundary_world(nullptr,nullptr);auto &bp=*boundary_world.Persistence;
    const auto bs=bp.ReadTerrainReadAdmissionSource(boundary_world);
    const std::array<bool,3> boundary{UWorldPersistence::kMaxPendingTerrainColumnLoads==32&&UWorldPersistence::kMaxTerrainReadOwners==256,
      bs.plans==0&&bs.cooldowns==0,bs.Complete()&&bp.IsTerrainReadAdmissionSourceBound(boundary_world,bs)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","terrain-read-admission-i04.v1"},{"status","FAIL"},
      {"boundary_checks",boundary},{"exception","actual terrain read-owner cap source boundary"},{"N11_complete",false}};
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(Clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(root),"fresh read-admission output");
    Json pressure,full,expired,retry,mixed,cancelled;size_t query_attempts=SIZE_MAX;TerrainReadAdmissionSource retired_world;
    {
      UWorld world(nullptr,nullptr);Configure(world,root/"plans");auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
      for(int x=0;x<34;++x)BadFrame(world,{x,0,0});
      Gate gate;Resume resume{gate};Park(io,gate);
      bool query_okay=true;
      {
        std::array<TerrainReadAdmissionSource,8> sources;
        observation::Scope refuse(0);
        for(auto &s:sources){s=p.ReadTerrainReadAdmissionSource(world);query_okay&=s.Complete()&&p.IsTerrainReadAdmissionSourceBound(world,s);}
        query_attempts=observation::Snapshot().attempts;
      }
      Require(query_okay&&!query_attempts,"eight actual read source queries allocate0");
      const auto base=p.ReadTerrainReadAdmissionSource(world);auto missing=base;missing.covered&=~2u;
      auto zero=base;zero.owner_limit=0;auto overflow=base;overflow.owner_limit=SIZE_MAX;
      auto excessive=base;excessive.plans=33;auto forged=base;forged.owner_limit=257;
      Require(!missing.Complete()&&!zero.Complete()&&!overflow.ReadObligationsUpper()&&!excessive.Complete()&&!p.IsTerrainReadAdmissionSourceBound(world,forged),"missing/zero/overflow/below-live/forged source rejects");
      UWorld other(nullptr,nullptr);Require(!p.IsTerrainReadAdmissionSourceBound(other,base),"foreign world source rejects");
      for(int x=0;x<31;++x)Require(p.RequestAsyncTerrainColumnLoad(world,{x,0,0},10000+x)==TerrainColumnRead::Pending,"ordinary cold plans occupy31 slots");
      Require(p.RequestAsyncTerrainColumnLoad(world,{31,0,0},10031)==TerrainColumnRead::Deferred,"32nd cold plan preserves resident lane");
      world.BlockWorld.SetBlock({31*CHUNK_SIZE+1,-63,1},8);
      Require(p.RequestAsyncTerrainColumnLoad(world,{31,0,0},10031)==TerrainColumnRead::Pending,"actual resident takes reserved32nd plan");
      world.BlockWorld.SetBlock({32*CHUNK_SIZE+1,-63,1},8);
      Require(p.RequestAsyncTerrainColumnLoad(world,{32,0,0},10032)==TerrainColumnRead::Deferred,"33rd plan refuses even for resident");
      pressure=View(p,world);Require(p.PendingAsyncColumnLoadSlices.at({31,0,0}).demand_id==10031,"original admitted demand identity retained");
      for(int x=0;x<32;++x)p.CancelAsyncTerrainColumnLoad(world,{x,0,0});
      gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(5)),"cancelled actual readers retire");
      io.NoteLoadCancellation();io.DiscardCancelledLoads();Require(io.GetOutstandingLoadCount()==0&&p.PendingAsyncColumnLoadSlices.empty(),"plan and physical read owners retire independently");
      cancelled=View(p,world);
      Require(world.BlockWorld.GetBlock({31*CHUNK_SIZE+1,-63,1})==8,"resident data survives cancelled plan pressure");
      const auto before=p.ReadTerrainReadAdmissionSource(world);p.SetWorldFolderPath((root/"new-folder").string());
      Require(!p.IsTerrainReadAdmissionSourceBound(world,before),"folder epoch invalidates prior read source");
      retired_world=p.ReadTerrainReadAdmissionSource(world);
    }
    Require(!retired_world.Complete(),"retired world source cannot qualify a replacement");
    {
      UWorld world(nullptr,nullptr);Configure(world,root/"cooldowns");auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
      for(int x=0;x<257;++x){BadFrame(world,{x,0,1});world.BlockWorld.SetBlock({x*CHUNK_SIZE+1,-63,CHUNK_SIZE+1},8);}
      for(int wave=0;wave<8;++wave)
      {
        for(int i=0;i<32;++i){const int x=wave*32+i;Require(p.RequestAsyncTerrainColumnLoad(world,{x,0,1},20000+x)==TerrainColumnRead::Pending,"real resident read admitted within combined cap");}
        if(wave==7)mixed=View(p,world);
        int ticks=0;while(!p.PendingAsyncColumnLoadSlices.empty()&&ticks++<16)
        {Require(io.WaitIdleFor(std::chrono::seconds(5)),"real invalid binary reads finish");p.TickAsyncChunkIo(world,256,1000.0);}
        Require(p.PendingAsyncColumnLoadSlices.empty()&&p.FailedColumnRetryAfter.size()==size_t((wave+1)*32),"exhausted real retry plans become exactly one cooldown each");
        Require(p.RequestAsyncTerrainColumnLoad(world,{wave*32,0,1},20000+wave*32)==TerrainColumnRead::Deferred,"production default cooldown defers original coordinate");
        // Extend only deadlines of already production-created cooldowns so
        // pressure does not depend on host filesystem speed. No owners added.
        for(auto &entry:p.FailedColumnRetryAfter)entry.second=Clock::now()+std::chrono::seconds(60);
      }
      full=View(p,world);Require(p.RequestAsyncTerrainColumnLoad(world,{256,0,1},20256)==TerrainColumnRead::Deferred,"257th combined owner refused by actual producer");
      p.ExpireTerrainReadCooldowns(Clock::now()+std::chrono::seconds(120));expired=View(p,world);
      Require(p.FailedColumnRetryAfter.empty()&&p.RequestAsyncTerrainColumnLoad(world,{0,0,1},20000)==TerrainColumnRead::Pending,"expiry admits original coordinate without changing producer limits");
      retry=View(p,world);p.CancelAsyncTerrainColumnLoad(world,{0,0,1});Require(io.WaitIdleFor(std::chrono::seconds(5)),"last retry worker retires");io.NoteLoadCancellation();io.DiscardCancelledLoads();
      Require(p.PendingAsyncColumnLoadSlices.empty()&&!io.GetOutstandingLoadCount()&&world.BlockWorld.GetBlock({1,-63,CHUNK_SIZE+1})==8,"retry cancellation preserves original resident data");
    }
    return {{"schema","terrain-read-admission-i04.v1"},{"status","PASS_SCOPED_N11_II_I04_READ_ADMISSION"},{"boundary_checks",boundary},
      {"pressure",pressure},{"cancelled",cancelled},{"mixed",mixed},{"combined_full",full},{"after_expiry",expired},{"original_retry",retry},
      {"source_query_count",8},{"source_query_requests",query_attempts},{"model_guards",true},{"foreign_and_folder_epoch_rejected",true},{"world_retirement_rejected",true},
      {"production_created_cooldowns",256},{"cooldown_deadlines_extended_for_pressure_only",true},{"original_data_retained",true},
      {"N11_complete",false},{"whole_N_qualified",false}};
  }
};
}
