#pragma once
#include "World/Streaming/TerrainQueueStorage.h"
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"
#include "Test/BoundaryRepairEnvelopeFixture.h"
#include "Test/OrdinaryNewObservation.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunQueueStorage()
{
  using Storage=TerrainQueueStorage;
  Json out={{"status","FAIL"},{"rows",Json::array()}};
  try
  {
    UWorld world(nullptr,nullptr);
    UWorldStreaming foreign;
    const auto other=Storage::Read(foreign,0,0,0).value();
    for (int n : {0,1,7,8,9,63,64,65,255,256,257,511,512,513,1025})
    {
      size_t live{},peak{},after{},carried{},limit{},transient{},slots{};
      {
        UWorldStreaming s;
        auto &c=s.GetEmergeCoordinator();
        const auto read=[&](size_t columns) {
          const auto before=observation::Snapshot().attempts;
          const auto p=Storage::Read(s,2*columns,columns,columns);
          Require(p && observation::Snapshot().attempts==before,"projection must allocate zero");
          return *p;
        };
        const auto fill=[&]() {
          for (int x=-n;x<0;++x)
          {
            for (int y : {-3,2}) s.QueueTerrainPhysicsSeed({x,y,1});
            s.QueueTerrainShoreSeal({x,2,1},false);
            BoundaryRepairEnvelopeProbe::QueueFace(c,{x,-3,1});
          }
        };
        observation::Scope scope;
        const auto p=read(n);
        limit=p.retained;
        transient=p.transient;
        slots=p.face_slots;
        Require(!p.Covers(other) && !Storage::Read(s,{},0,0) && !Storage::Read(s,0,{},0) &&
                !Storage::Read(s,0,0,{}) && !Storage::Read(s,SIZE_MAX,0,0) &&
                !Storage::Read(s,0,SIZE_MAX,0) && !Storage::Read(s,0,0,SIZE_MAX) &&
                !Storage::Read(s,0,0,SIZE_MAX/64),"unknown input, owner or overflow");
        fill();
        const auto initial=read(0);
        Require(initial.seeds==2*size_t(n) && initial.shores==size_t(n) &&
                initial.faces==size_t(n) && p.Covers(initial),"initial membership");
        for (int x=-n;x<0;++x) s.QueueTerrainShoreSeal({x,-3,1},true);
        Require(s.DeferredIntraChunkSealNeeded.size()==size_t(n) && p.Covers(read(0)),
                "late intra upgrade");
        const auto attempts=observation::Snapshot().attempts;
        fill();
        Require(attempts==observation::Snapshot().attempts,"duplicate allocation");
        for (int x=-n;x<0;++x)
          Require(s.DeferredPhysicsSeedBySection.count({x,-3,1}) &&
                  s.DeferredPhysicsSeedBySection.count({x,2,1}) &&
                  s.DeferredShoreSealQueue[x+n]==glm::ivec3(x,0,1) &&
                  s.DeferredIntraChunkSealNeeded.count({x,0,1}) &&
                  BoundaryRepairEnvelopeProbe::HasFace(c,x+n,{x,-3,1}),"exact key");
        live=observation::Snapshot().live;
        BoundaryRepairEnvelopeProbe::DrainFaces(c,world,n);
        Require(s.TryRetireTerrainWorkForWorldReplace(),"seed and shore retirement");
        const auto empty=read(0);
        after=observation::Snapshot().live;
        carried=empty.retained;
        Require(!empty.seeds && !empty.shores && !empty.faces && p.Covers(empty) &&
                empty.face_slots==slots && after<=carried,"historical backing");
        const auto reuse=read(n);
        Require(p.Covers(reuse),"reuse projection");
        fill();
        Require(reuse.Covers(read(0)) && observation::Snapshot().live<=reuse.retained,"reuse live");
        peak=observation::Snapshot().peak;
        Require(live<=limit && peak<=transient,"queue storage projection");
      }
      Require(!observation::Snapshot().live && !observation::Snapshot().blocks,"owner destruction");
      out["rows"].push_back({{"columns",n},{"live",live},{"peak",peak},{"retained",limit},
          {"transient",transient},{"after",after},{"carried",carried},{"face_slots",slots}});
    }
    out["status"]="PASS";
  }
  catch(const std::exception &error) { out["exception"]=error.what(); }
  return out;
}
}
