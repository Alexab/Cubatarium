#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"
#include "Test/OrdinaryNewObservation.h"

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunSeedSealStorage()
{
  Json out = {{"status","FAIL"},{"prefixes",Json::array()}};
  try
  {
    using Stream = UWorldStreaming;
    const auto intact = [](const Stream &s) {
      if (s.DeferredPhysicsSeedQueue.size() != s.DeferredPhysicsSeedBySection.size() ||
          s.DeferredShoreSealQueue.size() != s.DeferredShoreSealQueued.size())
        return false;
      for (auto it=s.DeferredPhysicsSeedQueue.begin(); it!=s.DeferredPhysicsSeedQueue.end(); ++it)
        if (s.DeferredPhysicsSeedBySection.at(it->Section) != it)
          return false;
      for (const auto &column : s.DeferredShoreSealQueue)
        if (column.y || !s.DeferredShoreSealQueued.count(column) ||
            std::count(s.DeferredShoreSealQueue.begin(),s.DeferredShoreSealQueue.end(),column)!=1)
          return false;
      for (const auto &column : s.DeferredIntraChunkSealNeeded)
        if (!s.DeferredShoreSealQueued.count(column))
          return false;
      return true;
    };
    const auto empty = [&](const Stream &s) {
      return intact(s) && s.DeferredPhysicsSeedQueue.empty() && s.DeferredShoreSealQueue.empty();
    };
    const glm::ivec3 target(-37,-4,9), ground(-37,0,9);
    for (int kind=0; kind<4; ++kind)
      for (int count : {0,8})
      {
        bool complete = false;
        for (size_t prefix=0; prefix<=16 && !complete; ++prefix)
        {
          size_t requests=0;
          {
            Stream s;
            for (int i=0; i<count; ++i)
            {
              s.QueueTerrainPhysicsSeed({i,-3,2});
              s.QueueTerrainShoreSeal({i,0,2},true);
            }
            if (kind==3) s.QueueTerrainShoreSeal(ground,false);
            const auto admit = [&] {
              if (kind==0) s.QueueTerrainPhysicsSeed(target);
              else s.QueueTerrainShoreSeal(target,kind>=2);
            };
            bool refused = false;
            {
              observation::Scope stop(prefix);
              try { admit(); }
              catch (const std::bad_alloc &) { refused = true; }
              requests = observation::Snapshot().attempts;
            }
            if (refused)
            {
              Require(requests==prefix+1 && intact(s) &&
                      s.DeferredPhysicsSeedQueue.size()==size_t(count) &&
                      s.DeferredShoreSealQueue.size()==size_t(count+(kind==3)) &&
                      s.DeferredShoreSealQueued.count(ground)==size_t(kind==3) &&
                      !s.DeferredIntraChunkSealNeeded.count(ground) &&
                      !s.DeferredPhysicsSeedBySection.count(target), "failed admission left partial work");
              admit();
            }
            else
            {
              Require(requests==prefix && prefix>0, "missing refusal boundary");
              complete=true;
            }
            admit();
            Require(intact(s) && s.DeferredPhysicsSeedBySection.count(target)==size_t(kind==0) &&
                    s.DeferredShoreSealQueued.count(ground)==size_t(kind!=0) &&
                    s.DeferredIntraChunkSealNeeded.count(ground)==size_t(kind>=2),
                    "retry did not publish exactly one owner");
            for (int i=0; i<count; ++i)
              Require(s.DeferredPhysicsSeedBySection.count({i,-3,2}) &&
                      s.DeferredShoreSealQueue[i]==glm::ivec3(i,0,2) &&
                      s.DeferredIntraChunkSealNeeded.count({i,0,2}), "predecessor changed");
            Require(s.TryRetireTerrainWorkForWorldReplace() && empty(s), "retry retirement");
          }
          Require(!observation::Snapshot().live && !observation::Snapshot().blocks,
                  "allocation outlived stream");
          if (complete)
            out["prefixes"].push_back({{"kind",kind},{"prior",count},{"refused",prefix}});
        }
        Require(complete,"refusal coverage exceeded limit");
      }

    size_t live, peak, after, attempts, duplicates;
    StlSourceStorage list, seed, shore, intra;
    {
      Stream s;
      const auto fill = [&] {
        for (int x=-64; x<64; ++x)
        {
          for (int y=-4; y<0; ++y) s.QueueTerrainPhysicsSeed({x,y,9});
          s.QueueTerrainShoreSeal({x,3,9},false);
          s.QueueTerrainShoreSeal({x,-4,9},true);
        }
      };
      {
        observation::Scope measure;
        fill();
        const auto snapshot=observation::Snapshot();
        live=snapshot.live;
        peak=snapshot.peak;
        attempts=snapshot.attempts;
        auto &first=s.DeferredPhysicsSeedQueue.front();
        first.FallingSeeded=true;
        fill();
        duplicates=observation::Snapshot().attempts-attempts;
        Require(!duplicates && first.Rescan && intact(s) && s.DeferredPhysicsSeedQueue.size()==512 &&
                s.DeferredShoreSealQueue.size()==128 && s.DeferredIntraChunkSealNeeded.size()==128,
                "duplicate arrival changed ownership or missed rescan");
        list.List(s.DeferredPhysicsSeedQueue);
        seed.Hash(s.DeferredPhysicsSeedBySection);
        shore.Hash(s.DeferredShoreSealQueued);
        intra.Hash(s.DeferredIntraChunkSealNeeded);
      }
      Require(s.TryRetireTerrainWorkForWorldReplace() && empty(s), "world replacement clears work");
      after=observation::Snapshot().live;
      fill();
      Require(intact(s) && s.DeferredPhysicsSeedQueue.size()==512 &&
              s.DeferredShoreSealQueue.size()==128 && s.TryRetireTerrainWorkForWorldReplace() &&
              empty(s), "re-admission after replacement");
    }
    const auto end=observation::Snapshot();
    Require(!end.live && !end.blocks && live && after<live && peak>=live, "queue storage retirement");
    // Pinned MSVC uses one 12-byte coordinate per block, a power-of-two
    // pointer map, and grows before exhausting the last unused block.
    static_assert(sizeof(glm::ivec3)==12);
    StlSourceStorage total;
    for (auto part : {list.bytes,seed.bytes,shore.bytes,intra.bytes})
    {
      Require(part.supported && !part.overflow,"unsupported node layout");
      total.Add(part.requested);
    }
    const size_t deque_upper=256*(sizeof(void*)+sizeof(glm::ivec3));
    total.Add(deque_upper);
    Require(total.bytes.supported && live<=total.bytes.requested,"retained queue storage exceeds bound");
    out["storage"]={{"seed_count",512},{"shore_count",128},{"intra_count",128},
      {"seed_list",list.bytes.requested},{"seed_index",seed.bytes.requested},
      {"shore_index",shore.bytes.requested},{"intra_index",intra.bytes.requested},
      {"deque_upper",deque_upper},{"upper",total.bytes.requested},{"live_growth",live},
      {"peak_growth",peak},{"after_clear",after},{"allocations",attempts},
      {"duplicate_allocations",duplicates},{"after_destruction",end.live}};
    out["status"]="PASS";
  }
  catch (const std::exception &error) { out["exception"]=error.what(); }
  return out;
}
}
