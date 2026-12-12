#pragma once
#include "World/Streaming/TerrainQueueIngress.h"
#include "Test/MemberCallbackStorageFixture.h"
#include "Test/TerrainQueueStorageFixture.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunQueueIngress(const std::filesystem::path &report)
{
  using D=TerrainQueueIngress;
  using Cell=MemberCallbackCell;
  using Setup=CooperativeTerrainHandoffSourceProbe;
  Json out={{"status","FAIL"}};
  TerrainPublicEditContext context;
  try
  {
    const auto signed_band=D::Bounds({-49,16,0},2,1,true);
    Require(signed_band && signed_band->bands==6 && signed_band->shores==10 &&
            signed_band->seeds==606 && !D::Bounds({10,9,0},1,1,false) &&
            !D::Bounds({},SIZE_MAX,0,true) && !D::Bounds({},1,SIZE_MAX,false) &&
            !D::Bounds({},SIZE_MAX/2,0,false),"signed footprint and checked rejection");
    context.Init();
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json") &&
            UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json") &&
            UWorldGenPack::LoadPackId("default"),"queue content");
    UWorld w(nullptr,nullptr),foreign(nullptr,nullptr);
    Setup::Configure(w,report.string()+".data");
    auto &s=*w.Streaming;
    const glm::ivec3 key{-20,0,30};
    Require(!D::Terrain(w,s.ReadTerrainAdmittedUnionSource(w)) &&
            !D::Face(w,Cell::FaceDebt,key,0),"unpublished source or callback");
    PhysicsFeatureFlags flags;
    flags.EnableFalling=true;
    w.SetPhysicsProfile(PhysicsProfile::Standard);
    w.SetPhysicsFeatureFlags(flags);
    Setup::Disk(w,key);
    auto &stream=*s.GetStreamer();
    stream.SetRequiredDataDomain(key,0,true);
    const auto stale=s.ReadTerrainAdmittedUnionSource(w);
    Require(D::Terrain(w,stale) && !D::Terrain(foreign,stale),"foreign terrain packet");
    w.AdvanceStreamingFrameEpoch();
    Require(!D::Terrain(w,stale),"stale admission");
    s.QueueTerrainShoreSeal(key,false);
    const auto packet=s.ReadTerrainAdmittedUnionSource(w);
    const auto before=TerrainQueueStorage::Read(s,0,0,0).value();
    const auto bound=D::Terrain(w,packet).value();
    Require(bound.shores==1 && bound.seeds>=*packet.ColumnsUpper()+9,"carried seal band");
    {
      observation::Scope stop(0);
      Require(D::Terrain(w,packet).has_value() && !observation::Snapshot().attempts,"passive read");
    }
    s.QueueTerrainShoreSeal(key,true);
    UFrameDeadline::Get().BeginFrame(0);
    stream.EnsureDataColumns({key},1);
    const auto installed=TerrainQueueStorage::Read(s,0,0,0).value();
    out["disk"]={{"primary",*packet.ColumnsUpper()},{"seed_limit",bound.seeds},
                 {"seed_before",before.seeds},{"seed_after",installed.seeds},{"shore_after",installed.shores}};
    Require(w.BlockWorld.GetBlock(key*CHUNK_SIZE+glm::ivec3(1))==8 &&
            s.DeferredPhysicsSeedBySection.count(key) && s.DeferredIntraChunkSealNeeded.count(key) &&
            installed.seeds==before.seeds+1 && bound.Covers(installed),"disk seed and intra upgrade");

    CallbackRootSourceProbe::Install(w);
    CallbackRootSourceProbe::PrepareCoordinatorEvents(w);
    auto &cache=w.GetMeshService().GetCache();
    Require(!D::Face(w,Cell::SoftHeld,key,1),"wrong producer");
    for (auto cell : {Cell::FaceDebt,Cell::FaceMask,Cell::Boundary})
    {
      const auto target=key+glm::ivec3(0,cell==Cell::FaceDebt ? 0 : cell==Cell::FaceMask ? -1 : 1,0);
      const auto origin=TerrainQueueStorage::Read(s,0,0,0).value();
      for(int pass=0;pass<2;++pass)
      {
        std::optional<TerrainQueueStorage> limit;
        {
          observation::Scope stop(0);
          limit=D::Face(w,cell,target,1);
          Require(limit && !observation::Snapshot().attempts,"passive face source");
        }
        if(cell==Cell::FaceDebt) cache.NoteFaceDebt(target);
        else if(cell==Cell::FaceMask) cache.NoteFaceDebtOverlayMask(target,1);
        else cache.NoteBoundaryOverlayPublished(target,1);
        const auto actual=TerrainQueueStorage::Read(s,0,0,0).value();
        Require(limit->Covers(actual) && actual.faces==origin.faces+1 &&
                CallbackRootSourceProbe::CoordinatorOwnsDebt(w,target),"one exact face owner");
      }
    }
    out["faces"]=TerrainQueueStorage::Read(s,0,0,0).value().faces;
    out["signed_seed_limit"]=signed_band->seeds;
    out["status"]="PASS";
  }
  catch(const std::exception &error) { out["exception"]=error.what(); }
  return out;
}
}
