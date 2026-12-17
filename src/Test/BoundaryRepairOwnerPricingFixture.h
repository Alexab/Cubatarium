#pragma once
#include "Test/BoundaryRepairEnvelopeFixture.h"
#include "Core/Memory/StlSourceStorage.h"
#include <optional>
#include <cstdio>

namespace cutum
{
struct BoundaryRepairPricingObservation
{
  static inline std::array<size_t,128> requests{},live_before{};
  static inline size_t count{};
  static void Observe(size_t bytes) noexcept
  {
    if (!observation::State.active) return;
    if (count < requests.size())
    {requests[count]=bytes;live_before[count]=observation::State.live;}
    ++count;
  }
  struct Scope
  {
    Scope(){requests={};live_before={};count=0;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;}
  };
};

inline BoundaryRepairEnvelopeProbe::Json BoundaryRepairEnvelopeProbe::RunPricing()
{
  using Watch=BoundaryRepairPricingObservation;
  using Owner=decltype(UChunkEmergeCoordinator::SeaSeamRemeshCoalesceCols);
  Json out={{"schema","boundary-repair-owner-pricing-m05.v1"},{"status","FAIL"},
    {"C03_complete",false},{"M05_complete",false},{"N14_complete",false},
    {"producer_cardinality_bound",false},{"actual_callback_execution",false}};
  try
  {
    Require(StlSourceStorage::SupportedProfile(),"unsupported STL cannot qualify an owner price");
    constexpr int lo=std::numeric_limits<int>::min(),hi=std::numeric_limits<int>::max();
    const std::array<glm::ivec3,14> coordinates={{{0,0,0},{4194304,0,0},{-1,0,0},{-4194305,0,0},
      {0,1024,0},{0,-512,0},{0,512,0},{lo,0,hi},{hi,lo,lo},{lo,hi,lo},{0,lo,0},{0,hi,0},{2,0,0},{0,1,0}}};
    auto own=[](const UChunkEmergeCoordinator &c)
    {StlSourceStorage s;s.Hash(c.SeaSeamRemeshCoalesceCols);return s.bytes;};
    auto total=[](const UChunkEmergeCoordinator &c)
    {
      StlSourceStorage s;
      s.Hash(c.SoftDeferEmptyAgeFrames);s.Hash(c.SoftDeferEmptyOwned);
      s.Hash(c.SoftDeferUnderfeetMarkEpoch);s.Hash(c.SoftDeferEmptyPrevSeen);
      s.Hash(c.SeaSeamRemeshCoalesceCols);s.Hash(c.PendingFaceDebtRepairSet_);
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
      // Unlike the empty hash list, deque retains a real proxy even in Release.
      // Its default constructor has no map/blocks,but owns this typed request.
      s.Add(sizeof(std::_Container_proxy));
#endif
      return s.bytes;
    };
    ProceduralSettings settings;
    // The separately owned Flow executor is not a coordinator subobject.
    // Warm its existing global BeginFrame path outside the measured epoch.
    {UChunkEmergeCoordinator warm;warm.BeginFrame(settings,0.0f,4);}
    struct Sample {size_t members{},buckets{},owner{},all{},observed{},attempts{};};
    std::array<Sample,18> samples{};size_t sample_count{},ctor_attempts{},all_attempts{},insert_attempts{},peak{},peak_events{};
    std::array<size_t,128> requests{},before{};
    bool queries=true,duplicate_zero=false,clear_zero=false,retired=false;
    {
      observation::Scope measured;Watch::Scope watch;
      {
        UChunkEmergeCoordinator c;
        ctor_attempts=observation::State.attempts;
        Require(c.PendingFaceDebtRepairs_.empty(),"fresh deque has no face debt");
        auto take=[&]()
        {
          const size_t attempts=observation::State.attempts;
          observation::State.fail_after=attempts;
          const auto one=own(c),all=total(c);
          queries=queries && observation::State.attempts==attempts;
          observation::State.fail_after=SIZE_MAX;
          if (!(one.supported && !one.overflow && all.supported && !all.overflow && all.requested==observation::State.live))
          {
            std::fprintf(stderr,"pricing mismatch sample=%zu modeled=%zu observed=%zu owner=%zu requests=%zu\n",sample_count,all.requested,observation::State.live,one.requested,Watch::count);
            for(size_t i=0;i<Watch::count&&i<Watch::requests.size();++i)
              std::fprintf(stderr,"request[%zu]=%zu live_before=%zu\n",i,Watch::requests[i],Watch::live_before[i]);
          }
          Require(one.supported && !one.overflow && all.supported && !all.overflow && all.requested==observation::State.live,"full source equals real allocator requests including constructor");
          Require(sample_count<samples.size(),"complete finite pricing samples");
          samples[sample_count++]={c.SeaSeamRemeshCoalesceCols.size(),c.SeaSeamRemeshCoalesceCols.bucket_count(),one.requested,all.requested,observation::State.live,attempts};
        };
        take();
        for(auto coord:coordinates){Require(c.TryCoalesceSeaSeamRemesh(coord),"real mutator keeps every exact signed XYZ key");take();}
        all_attempts=observation::State.attempts;insert_attempts=all_attempts-ctor_attempts;
        Require(all_attempts==Watch::count && Watch::count<=requests.size(),"complete real constructor/insertion allocation witness");requests=Watch::requests;before=Watch::live_before;
        const size_t old_attempts=observation::State.attempts;
        observation::State.fail_after=old_attempts;
        for(auto coord:coordinates)Require(!c.TryCoalesceSeaSeamRemesh(coord),"same key coalesces through real method");
        duplicate_zero=observation::State.attempts==old_attempts;
        observation::State.fail_after=SIZE_MAX;take();
        c.BeginFrame(settings,0.0f,4);
        clear_zero=c.SeaSeamRemeshCoalesceCols.empty() && observation::State.attempts==old_attempts;
        take();Require(c.TryCoalesceSeaSeamRemesh(coordinates.front()),"real next-frame mutation readmits key");take();
        peak=observation::State.peak;
      }
      retired=observation::State.live==0 && observation::State.blocks==0;
    }
    Require(sample_count==18 && queries && duplicate_zero && clear_zero && retired,"full owner phases and real destruction verified");
    Require(insert_attempts==15,"all original15 insertion cutoffs retained");
    // Only the pre-clear constructor/insertion events are archived here.
    // Their maximum live-before+request captures actual old/new rehash overlap.
    for(size_t i=0;i<all_attempts;++i)peak_events=std::max(peak_events,before[i]+requests[i]);
    Require(peak_events==peak,"raw successful allocation events reconstruct actual peak");
    Json insert_refusals=Json::array(),ctor_refusals=Json::array();
    for(size_t cutoff=0;cutoff<insert_attempts;++cutoff)
    {
      bool denied=false,preserved=false,retry=false,zero=false;size_t accepted=0,denials=0;
      {
        observation::Scope measured;
        {
          UChunkEmergeCoordinator c;
          observation::State.fail_after=observation::State.attempts+cutoff;
          try {for(auto coord:coordinates){Require(c.TryCoalesceSeaSeamRemesh(coord),"new key admitted");++accepted;}}
          catch(const std::bad_alloc &){denied=true;}
          denials=observation::State.refusals;observation::State.fail_after=SIZE_MAX;
          preserved=c.SeaSeamRemeshCoalesceCols.size()==accepted;
          for(size_t i=0;i<accepted;++i)preserved=preserved&&c.SeaSeamRemeshCoalesceCols.count(coordinates[i])==1;
          const auto after=total(c);preserved=preserved&&after.supported&&after.requested==observation::State.live;
          for(auto coord:coordinates)c.TryCoalesceSeaSeamRemesh(coord);
          const auto complete=total(c);retry=c.SeaSeamRemeshCoalesceCols.size()==14&&complete.supported&&complete.requested==observation::State.live;
        }
        zero=observation::State.live==0&&observation::State.blocks==0;
      }
      Require(denied&&denials==1&&preserved&&retry&&zero,"real insertion refusal retains price/membership,identical retry and final retirement");
      insert_refusals.push_back({{"prefix",cutoff},{"refused",denied},{"refusals",denials},{"accepted",accepted},{"source_and_membership_preserved",preserved},{"same_input_retry",retry},{"retired0",zero}});
    }
    size_t heap_requested=0,heap_attempts=0;
    {
      observation::Scope measured;
      {
        auto c=std::make_unique<UChunkEmergeCoordinator>();
        const auto model=total(*c);
        heap_requested=observation::State.live;heap_attempts=observation::State.attempts;
        Require(model.supported && model.requested+sizeof(UChunkEmergeCoordinator)==heap_requested,"unique owner object charged once with all constructor backing");
      }
      Require(observation::State.live==0 && observation::State.blocks==0,"heap constructor source retires0");
    }
    Require(heap_attempts==ctor_attempts+1,"real unique owner adds exactly one object request");
    for(size_t cutoff=0;cutoff<heap_attempts;++cutoff)
    {
      bool denied=false,unwound=false,retry=false,zero=false;
      {
        observation::Scope measured(cutoff);
        try {auto c=std::make_unique<UChunkEmergeCoordinator>();}
        catch(const std::bad_alloc &){denied=true;}
        unwound=observation::State.live==0&&observation::State.blocks==0;
        observation::State.fail_after=SIZE_MAX;
        {auto c=std::make_unique<UChunkEmergeCoordinator>();const auto s=total(*c);retry=s.supported&&s.requested+sizeof(UChunkEmergeCoordinator)==observation::State.live;}
        zero=observation::State.live==0&&observation::State.blocks==0;
      }
      Require(denied&&unwound&&retry&&zero,"constructor refusal unwinds all subobjects and identical retry retires0");
      ctor_refusals.push_back({{"prefix",cutoff},{"refused",denied},{"unwound0",unwound},{"same_input_retry",retry},{"retired0",zero}});
    }
    out["samples"]=Json::array();
    for(size_t i=0;i<sample_count;++i){const auto s=samples[i];out["samples"].push_back({{"index",i},{"members",s.members},{"buckets",s.buckets},{"coalescing_requested",s.owner},{"all_constructor_hashes_requested",s.all},{"observed_live",s.observed},{"attempts",s.attempts}});}
    out["allocation_events"]=Json::array();
    for(size_t i=0;i<all_attempts;++i)out["allocation_events"].push_back({{"index",i},{"request",requests[i]},{"live_before",before[i]}});
    out["constructor_requests"]=ctor_attempts;out["heap_constructor_requests"]=heap_attempts;out["heap_constructor_requested_bytes"]=heap_requested;out["insertion_requests"]=insert_attempts;
    out["constructor_refusals"]=ctor_refusals;out["insertion_refusals"]=insert_refusals;
    out["owner_inline_bytes"]=sizeof(Owner);out["coordinator_inline_bytes"]=sizeof(UChunkEmergeCoordinator);
    out["inline_owner_already_embedded"]=true;out["key_payload_bytes"]=sizeof(Owner::key_type);
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    out["node_request_bytes"]=sizeof(std::_List_node<Owner::value_type,void*>);
#endif
    out["constructor_storage_included"]=true;out["separately_owned_flow_executor_prewarmed"]=true;
    out["allocation_free_source_queries_under_refusal"]=queries;out["duplicate_requests0"]=duplicate_zero;
    out["frame_clear_requests0"]=clear_zero;out["actual_destructor_retired0"]=retired;
    out["observed_peak"]=peak;out["event_peak"]=peak_events;
    out["status"]="PASS_SCOPED_M05_FULL_COALESCING_OWNER_PRICE_REQUIRES_INGRESS_SOURCE_JOIN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  observation::BeforeAttempt=nullptr;return out;
}
}
