#pragma once
#include "Test/BoundaryRepairEnvelopeFixture.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Streaming/BoundarySpatialDomain.h"
#include "Core/Memory/StlSourceStorage.h"

namespace cutum
{
inline BoundaryRepairEnvelopeProbe::Json BoundaryRepairEnvelopeProbe::RunFaceStorage()
{
  Json out={{"status","FAIL"},{"prefixes",Json::array()}};
  try
  {
    using Owner=UChunkEmergeCoordinator;
    const auto key=[](int i) {return glm::ivec3{i-512,i%7-3,11};};
    const auto ordered=[&](const Owner &c,int first,int count) {
      const auto &fifo=c.PendingFaceDebtRepairs_;
      const auto &index=c.PendingFaceDebtRepairSet_;
      if (fifo.size()!=size_t(count) || fifo.size()!=index.size()) return false;
      for (int j=0;j<count;++j)
        if (fifo[j]!=key(first+j) || !index.count(fifo[j])) return false;
      return true;
    };
    for (int prior : {0,8,256})
    {
      bool complete=false;
      for (size_t prefix=0;prefix<=16 && !complete;++prefix)
      {
        {
          Owner c;
          for (int i=0;i<prior;++i) c.EnqueueFaceDebtRepair(key(i));
          bool refused=false;
          {
            observation::Scope stop(prefix);
            try { c.EnqueueFaceDebtRepair(key(prior)); }
            catch (const std::bad_alloc &) { refused=true; }
            Require(observation::Snapshot().attempts==prefix+size_t(refused),"allocation boundary");
          }
          if (refused)
          {
            Require(ordered(c,0,prior),"partial face owner after refusal");
            c.EnqueueFaceDebtRepair(key(prior));
          }
          else
          {
            Require(prefix>0,"expected physical requests");
            complete=true;
            out["prefixes"].push_back({{"prior",prior},{"refused",prefix}});
          }
          c.EnqueueFaceDebtRepair(key(prior));
          Require(ordered(c,0,prior+1),"retry changed FIFO");
        }
        Require(!observation::Snapshot().live,"retained admission storage");
      }
      Require(complete,"refusal sweep exhausted");
    }

    UWorld world(nullptr,nullptr);
    constexpr int n=257, batch=127, rounds=8;
    static_assert(sizeof(glm::ivec3)==12 && sizeof(void*)==8);
    // For this fixed profile the pinned one-element-block deque grows
    // through 512 slots. Rotation may populate every block in the map.
    StlSourceStorage fifo;
    fifo.Buffer(512,sizeof(void*));
    fifo.Add(512*sizeof(glm::ivec3));
    Require(fifo.bytes.supported && !fifo.bytes.overflow,"face deque layout");
    const auto deque_upper=fifo.bytes.requested;
    std::array<size_t,rounds> samples{};
    size_t sentinel=0;
    size_t live=0,peak=0,hash=0,after=0,duplicates=0;
    {
      Owner c;
      c.ResetFaceDebtEpoch(world);
      // The original sentinel survives all insertions. The initial bucket
      // array is replaced on growth and the new array is charged in full.
      StlSourceStorage empty, buckets;
      empty.Hash(c.PendingFaceDebtRepairSet_);
      buckets.Buffer(c.PendingFaceDebtRepairSet_.bucket_count(),2*sizeof(void*));
      Require(empty.bytes.requested>buckets.bytes.requested,"face hash sentinel");
      sentinel=empty.bytes.requested-buckets.bytes.requested;
      const auto epoch=c.FaceDebtWorldEpoch_;
      int first=0;
      {
        observation::Scope scope;
        for (int i=0;i<n;++i) c.EnqueueFaceDebtRepair(key(i));
        for (int cycle=0;cycle<rounds;++cycle)
        {
          const auto before=observation::Snapshot().attempts;
          for (int i=0;i<n;++i) c.EnqueueFaceDebtRepair(key(first+i));
          duplicates+=observation::Snapshot().attempts-before;
          c.DrainFaceDebtRepairs(world,0);
          Require(ordered(c,first,n),"paused face order");
          const auto drain=BoundarySpatialDomain::FaceDrain(c,batch);
          Require(drain && drain->retained==n && drain->attempts==batch &&
                  drain->transient_fronts==n+1,"continuation front");
          c.DrainFaceDebtRepairs(world,batch);
          first+=batch;
          Require(ordered(c,first,n-batch),"missing target retirement");
          for (int i=n-batch;i<n;++i) c.EnqueueFaceDebtRepair(key(first+i));
          Require(ordered(c,first,n),"replacement order");
          StlSourceStorage index;
          index.Hash(c.PendingFaceDebtRepairSet_);
          hash=index.bytes.requested-sentinel;
          const auto now=observation::Snapshot();
          live=now.live;
          samples[cycle]=live;
          peak=now.peak;
          Require(index.bytes.supported && !index.bytes.overflow && live,"face index layout");
        }
      }
      Require(!duplicates && world.TryAbandonTerrainForWorldReplace(),"face epoch replacement");
      c.ResetFaceDebtEpoch(world);
      after=observation::Snapshot().live;
      Require(epoch!=c.FaceDebtWorldEpoch_ && ordered(c,0,0) && after<live,"old epoch retained");
      c.EnqueueFaceDebtRepair(key(first));
      Require(ordered(c,first,1),"new epoch admission");
    }
    const auto end=observation::Snapshot();
    Require(!end.live && !end.blocks,"face destruction");
    out["storage"]={{"count",n},{"batch",batch},{"rounds",rounds},{"deque_upper",deque_upper},
      {"round_bytes",samples},{"constructor_sentinel",sentinel},
      {"index_upper",hash},{"live_growth",live},{"peak_growth",peak},{"after_epoch",after},
      {"duplicate_allocations",duplicates},{"after_destruction",end.live}};
    for (auto amount:samples) Require(amount<=hash+deque_upper,"face storage upper");
    Require(live==hash+deque_upper,"fully rotated face storage");
    out["status"]="PASS";
  }
  catch (const std::exception &error) { out["exception"]=error.what(); }
  return out;
}
}
