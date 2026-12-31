#pragma once
#include "Test/TerrainQueueIngressFixture.h"
#include "World/Streaming/TerrainQueueProfile.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunQueueProfile(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"}};
  TerrainPublicEditContext context;
  try
  {
    context.Init();
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json") &&
            UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json") &&
            UWorldGenPack::LoadPackId("default"),"profile content");
    UWorld w(nullptr,nullptr),other(nullptr,nullptr);
    CooperativeTerrainHandoffSourceProbe::Configure(w,report.string()+".data");
    CallbackRootSourceProbe::Install(w);
    CallbackRootSourceProbe::PrepareCoordinatorEvents(w);
    auto &s=*w.Streaming;
    s.GetStreamer()->SetRequiredDataDomain({-20,0,30},0,true);
    const auto initial=s.ReadTerrainAdmittedUnionSource(w);
    const auto full=TerrainQueueProfile::Begin(w).value();
    const auto limited=TerrainQueueProfile::Begin(w,8).value();
    auto &cache=w.GetMeshService().GetCache();
    constexpr auto cell=MemberCallbackCell::Boundary;
    const auto key=[](int i) {return glm::ivec3{-300-i,i%6-3,17};};
    Require(full.Limit().faces>41 && limited.Limit().faces==8 &&
            full.Terrain(w,initial) && limited.Terrain(w,initial) &&
            !full.Terrain(other,initial) && !full.Face(other,cell,key(0),1),"profile association");
    int denied=0;
    for(int i=0;i<41;++i)
    {
      const auto target=key(i);
      bool fits=false;
      {
        observation::Scope stop(0);
        fits=limited.Face(w,cell,target,1);
        Require(full.Face(w,cell,target,1) && !observation::Snapshot().attempts,"full admission");
      }
      if(i>=8)
      {
        Require(!fits && !CallbackRootSourceProbe::CoordinatorOwnsDebt(w,target) &&
                CallbackRootSourceProbe::CoordinatorOwnsDebt(w,key(i-8)),"refuse before mutation");
        ++denied;
        CallbackRootSourceProbe::ConsumeCoordinatorDebt(w,1);
        Require(!CallbackRootSourceProbe::CoordinatorOwnsDebt(w,key(i-8)) &&
                limited.Face(w,cell,target,1) && full.Face(w,cell,target,1),"capacity returned");
      }
      else Require(fits,"initial admission");
      cache.NoteBoundaryOverlayPublished(target,1);
      const auto actual=TerrainQueueStorage::Read(s,0,0,0).value();
      Require(CallbackRootSourceProbe::CoordinatorOwnsDebt(w,target) &&
              actual.faces==size_t(std::min(8,i+1)) &&
              full.Limit().Covers(actual) && limited.Limit().Covers(actual),"admitted owner");
    }
    const auto epoch=cache.GetCaptureStore().WorldEpoch();
    Require(w.TryAbandonTerrainForWorldReplace() && cache.GetCaptureStore().WorldEpoch()!=epoch &&
            !full.Face(w,cell,key(41),1) && !limited.Terrain(w,initial),"retired epoch");
    CallbackRootSourceProbe::PrepareCoordinatorEvents(w);
    Require(TerrainQueueStorage::Read(s,0,0,0).value().faces==0,"old epoch cleared");
    out["profile"]={{"face_limit",full.Limit().faces},{"retained",full.Limit().retained},
        {"transient",full.Limit().transient},{"small",limited.Limit().faces},
        {"accepted",41},{"refused_then_resumed",denied},{"retired",8}};
    out["status"]="PASS";
  }
  catch(const std::exception &error) { out["exception"]=error.what(); }
  return out;
}
}
