#pragma once
#include "World/Core/World.h"
#include "World/Streaming/WorldStreaming.h"
#include "Test/OrdinaryNewObservation.h"
#include <nlohmann/json.hpp>
#include <optional>

namespace cutum
{
inline nlohmann::json RunColumnInterestDomainBound()
{
  using Json=nlohmann::json;
  Json out={{"status","FAIL"},{"cases",Json::array()},{"K02_complete",false},{"M06_complete",false}};
  const auto require=[](bool b,const char *s){if(!b)throw std::runtime_error(s);};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    UWorld world(nullptr,nullptr);const auto *streaming=world.GetStreamingService();require(streaming,"actual world streaming owner");
    size_t comparisons=0,domains=0;
    const auto old=[](glm::ivec2 column,glm::ivec3 focus,int radius){return std::max(std::abs(int64_t(column.x)-focus.x),std::abs(int64_t(column.y)-focus.z))<=std::max(0,radius);};
    for(int fx=-4;fx<=4;++fx)for(int fz=-4;fz<=4;++fz)for(int radius=-2;radius<=5;++radius)
    {
      const glm::ivec3 focus(fx,17,fz);const auto domain=ColumnInterestDomain::Read(focus,radius);const uint64_t side=uint64_t(2*std::max(0,radius)+1);
      require(domain.ColumnsUpper()==side*side,"exact ordinary interest cardinality");++domains;
      for(int x=-8;x<=8;++x)for(int z=-8;z<=8;++z)
      {
        const glm::ivec2 key(x,z);const auto actual=streaming->ReadColumnRetentionOwnerSource(world,key,focus,radius);
        require(actual.Known()&&bool(actual.owners&1)==old(key,focus,radius)&&domain.Contains(key)==bool(actual.owners&1),"actual guard equals independent legacy Chebyshev predicate");++comparisons;
      }
    }
    pass("I01",{{"domains",domains},{"actual_guard_comparisons",comparisons}});
    const int low=(std::numeric_limits<int>::min)(),high=(std::numeric_limits<int>::max)();
    Json endpoints=Json::array();
    struct Example{glm::ivec3 focus;int radius;uint64_t expected;};
    for(const auto &example:{Example{{low,0,low},0,1},Example{{low,0,low},1,4},Example{{high,0,high},1,4},
      Example{{low,0,low},high,uint64_t{1}<<62},Example{{0,0,0},high,UINT64_C(18446744065119617025)},
      Example{{high,0,0},high,UINT64_C(9223372034707292160)},Example{{0,0,0},-9,1}})
    {
      const auto domain=ColumnInterestDomain::Read(example.focus,example.radius);require(domain.ColumnsUpper()==example.expected,"exact clipped endpoint cardinality");
      for(int x:{low,low+1,-1,0,1,high-1,high})for(int z:{low,low+1,-1,0,1,high-1,high})
      {
        const auto actual=streaming->ReadColumnRetentionOwnerSource(world,{x,z},example.focus,example.radius);
        require(actual.Known()&&bool(actual.owners&1)==old({x,z},example.focus,example.radius)&&domain.Contains({x,z})==bool(actual.owners&1),"signed endpoint actual guard equivalence");++comparisons;
      }
      endpoints.push_back({{"focus",{example.focus.x,example.focus.z}},{"radius",example.radius},{"columns",example.expected}});
    }
    ColumnInterestDomain impossible{low,high,low,high};require(!impossible.ColumnsUpper(),"full2^64 grid rejects overflow");
    ColumnInterestDomain inverted{1,0,0,0};require(!inverted.ColumnsUpper(),"invalid rectangle rejects qualification");
    pass("I02",{{"endpoints",endpoints},{"total_actual_guard_comparisons",comparisons},{"full_grid_overflow_rejected",true},{"inverted_rejected",true}});
    const glm::ivec2 key(2,2);const glm::ivec3 focus(0);constexpr int radius=3;
    const auto before=streaming->ReadColumnRetentionOwnerSource(world,key,focus,radius);
    require(before.Known()&&before.InterestColumnsUpper()==49&&streaming->IsColumnRetentionOwnerSourceCurrent(world,key,focus,radius,before),"actual same-call bound49");
    const auto clock=before.clock.lock();const auto refs=clock.use_count();size_t attempts=SIZE_MAX;bool passive=true;
    {observation::Scope denied(0);for(int n=0;n<8;++n){const auto s=streaming->ReadColumnRetentionOwnerSource(world,key,focus,radius);
      passive&=s.Same(before)&&s.InterestColumnsUpper()==49&&streaming->IsColumnRetentionOwnerSourceCurrent(world,key,focus,radius,s)&&clock.use_count()==refs;}
      attempts=observation::Snapshot().attempts;}
    require(passive&&!attempts&&clock.use_count()==refs,"passive8 bound reads allocate0 and preserve strong owners");
    auto missing=before;missing.covered&=~1u;require(!missing.InterestColumnsUpper(),"missing actual source coverage rejects bound");
    UWorld foreign(nullptr,nullptr);require(!foreign.GetStreamingService()->IsColumnRetentionOwnerSourceCurrent(foreign,key,focus,radius,before),"foreign actual world rejects source");
    world.AdvanceStreamingFrameEpoch();require(!streaming->IsColumnRetentionOwnerSourceCurrent(world,key,focus,radius,before),"actual frame advance rejects old source");
    pass("I03",{{"actual_columns",49},{"queries",8},{"query_requests",attempts},{"strong_count_preserved",true},{"missing_source_rejected",true},{"foreign_world_rejected",true},{"actual_frame_stale_rejected",true}});
    ColumnRetentionOwnerSource expired;{UWorld owner(nullptr,nullptr);expired=owner.GetStreamingService()->ReadColumnRetentionOwnerSource(owner,key,focus,radius);require(expired.InterestColumnsUpper()==49,"live actual owner bound");}
    require(expired.clock.expired()&&!expired.InterestColumnsUpper(),"actual last owner destruction expires bound");
    pass("I04",{{"actual_owner_expired",true},{"source_inline_bytes",sizeof(ColumnRetentionOwnerSource)},{"new_owner_fields",0},{"new_record_fields",0}});
    out["status"]="PASS_CURRENT_INTEREST_DOMAIN_ONLY_OTHER_FOUR_K02_CONTRIBUTIONS_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
