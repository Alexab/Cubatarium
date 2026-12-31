#pragma once
#include "Render/Mesh/DeferredRemeshStorage.h"
#include <deque>

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DirtyBacking()
{
  using D=DeferredRemeshStorage;
  using Json=nlohmann::json;
  static_assert(sizeof(DeferredRemeshRing)==sizeof(std::deque<glm::ivec3>));
  static_assert(alignof(DeferredRemeshRing)==alignof(std::deque<glm::ivec3>));
  auto check=[](bool pass,int line){
    if (!pass) throw std::runtime_error("deferred storage "+std::to_string(line));
  };
  auto key=[](int i){return glm::ivec3(-1000+i,-3,7);};
  Json out={{"layout",{sizeof(DeferredRemeshRing),sizeof(std::deque<glm::ivec3>)}},
            {"status","FAIL"}};
  size_t base{},peak{},checks{};
  std::array<D,4> sample{};
  D::Limits bound{};
  {
    observation::Scope scope;
    auto owner=std::make_unique<UChunkMeshCache>();
    auto &c=*owner;
    const auto initial=D::Read(c);
    check(initial.has_value(),__LINE__);
    base=observation::State.live-initial->bytes;
    const auto attempts=observation::State.attempts;
    const auto plan=initial->Project(c,321,513,256,true);
    check(plan && !initial->Project(c,std::nullopt,1,1,true) &&
        !initial->Project(c,1,SIZE_MAX,1,true) && !initial->Project(c,1,std::nullopt,1,true) &&
        attempts==observation::State.attempts,__LINE__);
    bound=*plan;
    auto verify=[&]{
      const auto count=observation::State.attempts;
      auto now=D::Read(c);
      check(now && observation::State.attempts==count && observation::State.live==base+now->bytes &&
            now->bytes<=bound.bytes && now->deferred.count<=bound.deferred.count &&
            now->after.count<=bound.after.count,__LINE__);
      ++checks;
      return *now;
    };
    sample[0]=verify();
    observation::State.peak=observation::State.live;
    for(int j=0;j<513;++j)
    {
      c.RequestRemeshAfterApply(key(j));
      if(j<256) check(c.DeferRemeshCoord(key(j)),__LINE__);
      verify();
    }
    check(!initial->Project(c,0,0,0,true) && !c.DeferRemeshCoord(key(256)) &&
          c.DeferRemeshCoord(key(5)),__LINE__);
    sample[1]=verify();
    peak=observation::State.peak-base;
    check(peak<=bound.transient,__LINE__);
    c.RemeshDeferredRing_.clear();
    c.RemeshDeferredSet_.clear();
    c.RemeshAfterApply.clear();
    sample[2]=verify();
    c.RequestRemeshAfterApply(key(42));
    check(c.DeferRemeshCoord(key(42)),__LINE__);
    sample[3]=verify();
  }
  check(!observation::State.live && !observation::State.blocks,__LINE__);
  for(const auto &s:sample)
    out["sources"].push_back({s.slots,s.deferred.count,s.deferred.buckets,
                              s.after.count,s.after.buckets,s.bytes});
  out["projection"]={bound.slots,bound.deferred.count,bound.deferred.buckets,
      bound.after.count,bound.after.buckets,bound.bytes,bound.transient,peak,
      bound.transfers,bound.dirty.transient,bound.combined,checks};
  auto owner=std::make_unique<UChunkMeshCache>();
  auto &c=*owner;
  for(int j=0;j<256;++j) check(c.DeferRemeshCoord(key(j)),__LINE__);
  auto held=D::Read(c);
  check(held && !held->Project(*std::make_unique<UChunkMeshCache>(),0,0,0,false),__LINE__);
  auto limit=held->Project(c,0,0,256,false);
  check(limit && limit->transfers==64,__LINE__);
  c.RequeueDeferredRemesh(256);
  for(int j=256;j<320;++j) check(c.DeferRemeshCoord(key(j)),__LINE__);
  c.RemoveChunk(key(133));
  check(!c.IsRemeshDeferred(key(133)) && c.DeferRemeshCoord(key(320)),__LINE__);
  for(int j=0;j<256;++j)
  {
    const auto k=key(j+64+(j>=69));
    check(c.RemeshDeferredRing_[j]==k && c.IsRemeshDeferred(k),__LINE__);
  }
  for(int j=0;j<64;++j) check(c.Dirty.Contains(key(j)),__LINE__);
  UBlockWorld world;
  for(int j=0;j<13;++j)
  {
    auto k=key(j+500);
    world.SetBlock(k*CHUNK_SIZE+glm::ivec3(1),8);
    c.RequestRemeshAfterApply(k);
  }
  const auto joined=D::Read(c);
  check(joined.has_value(),__LINE__);
  const auto transfer=joined->Project(c,0,0,256,true);
  check(transfer && transfer->transfers==77,__LINE__);
  c.RequeueDeferredRemesh(256);
  c.ReconcileRemeshAfterApply(world);
  check(c.RemeshAfterApply.size()==1 && c.Dirty.GetCount()==140,__LINE__);
  c.ReconcileRemeshAfterApply(world);
  const auto final=D::Read(c);
  const auto actual=c.Dirty.GetStorageSourceSnapshot().heap.requested;
  check(final && final->after.count==0 && final->deferred.count==192 &&
      c.Dirty.GetCount()==141 && actual<=transfer->dirty.retained &&
      actual+final->bytes<=transfer->combined,__LINE__);
  out["transfer"]={transfer->transfers,c.Dirty.GetCount(),final->deferred.count,
                   final->after.count,actual,final->bytes,transfer->combined};
  out["status"]="PASS_DEFERRED_BACKING";
  return out;
}
}
