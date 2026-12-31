#pragma once
#include "Test/TerrainCreatorSourceLayoutFixture.h"
#include <set>

namespace cutum
{
struct TerrainAdmittedBoundProbe
{
  using Json=nlohmann::json;
  using Kind=TerrainCreationProducerKind;
  static void Require(bool good,const char *why){if(!good)throw std::runtime_error(why);}
  template<size_t N> static uint64_t Footprint(const std::array<glm::ivec3,N> &input)
  {
    std::set<std::pair<int,int>> columns;
    for(const auto &p:input){const auto c=UChunkManager::WorldToChunk(p);columns.emplace(c.x,c.z);}
    return columns.size();
  }
  static Json Run()
  {
    Json out={{"status","FAIL"},{"cases",Json::array()},{"T02_complete",false},{"C08_complete",false}};
    const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    try
    {
      UBlockWorld world;auto &m=world.GetChunkManager();
      const auto upper=[&](uint64_t expected){const auto s=m.ReadTerrainAdmittedColumnSource();Require(s.ColumnsUpper()==expected&&m.IsTerrainAdmittedColumnSourceCurrent(s),"actual numeric input source and currentness");return s;};
      const std::array<glm::ivec3,3> input{glm::ivec3(-33,1,1),glm::ivec3(-1,1,1),glm::ivec3(-34,1,1)};
      const auto input_bound=Footprint(input);Require(input_bound==2,"independent immutable input has two horizontal columns");
      size_t witnesses=0,queries=0;bool closed=true;
      m.SetBeforeChunkAllocationFn([&]{++witnesses;size_t requests;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=m.ReadTerrainAdmittedColumnSource();closed&=s.ColumnsUpper()==input_bound&&m.IsTerrainAdmittedColumnSourceCurrent(s);++queries;}requests=observation::Snapshot().attempts;}closed&=!requests;});
      const auto cold=upper(0);
      {auto scope=m.BeginTerrainProducerInput(Kind::PublicEdit,input_bound);upper(input_bound);for(const auto &p:input)world.SetBlock(p,8);}
      m.SetBeforeChunkAllocationFn({});
      Require(closed&&witnesses==2&&queries==16&&m.GetResidentTerrainColumnCount()==2&&!m.IsTerrainAdmittedColumnSourceCurrent(cold),"real preallocation source covers immutable input without passive allocations");
      for(const auto &p:input)Require(world.GetBlock(p)==8,"actual admitted input data installed");upper(2);
      pass("B01",{{"input_distinct_columns",input_bound},{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"query_allocations",0},{"actual_installed_columns",2}});

      const glm::ivec3 refused_cell(33,1,1);const auto declarations=m.ReadTerrainCreationSource().declarations[0];
      size_t refused=0,recovery_requests=0;
      for(int attempt=0;attempt<8;++attempt)
      {
        std::optional<observation::Scope> recovery;
        m.SetBeforeChunkAllocationFn([&]{Require(m.ReadTerrainAdmittedColumnSource().ColumnsUpper()==3,"bound precedes actual refusal");recovery.emplace(0);throw std::bad_alloc{};});
        try{auto scope=m.BeginTerrainProducerInput(Kind::PublicEdit,uint64_t{1});world.SetBlock(refused_cell,8);}
        catch(const std::bad_alloc &){++refused;}
        recovery_requests+=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
        Require(m.GetResidentTerrainColumnCount()==2&&world.GetBlock(input[0])==8,"refusal retains original predecessor");upper(3);
      }
      {auto scope=m.BeginTerrainProducerInput(Kind::PublicEdit,uint64_t{1});world.SetBlock(refused_cell,8);}
      Require(refused==8&&!recovery_requests&&m.GetResidentTerrainColumnCount()==3&&world.GetBlock(refused_cell)==8&&m.ReadTerrainCreationSource().declarations[0]==declarations+9,"same actual input retries without historical bound growth");upper(3);
      pass("B02",{{"actual_refusals",refused},{"recovery_allocations",recovery_requests},{"legacy_attempt_increment",9},{"numeric_bound_each_attempt",3},{"actual_retry_columns",3}});

      const std::array<glm::ivec3,2> parent{glm::ivec3(65,1,1),glm::ivec3(97,1,1)};
      const std::array<glm::ivec3,3> child{glm::ivec3(129,1,1),glm::ivec3(161,1,1),glm::ivec3(193,1,1)};
      const auto parent_footprint=Footprint(parent),child_footprint=Footprint(child);
      {auto outer=m.BeginTerrainProducerInput(Kind::PublicEdit,parent_footprint);upper(3+parent_footprint);
        {auto inner=m.BeginTerrainProducerInput(Kind::Buffer,child_footprint);upper(3+parent_footprint+child_footprint);for(const auto &p:child)world.SetBlock(p,8);}
        upper(8);for(const auto &p:parent)world.SetBlock(p,8);}
      Require(m.GetResidentTerrainColumnCount()==8,"actual nested writes include outstanding parent and child");upper(8);
      for(const auto &p:parent)Require(world.GetBlock(p)==8,"parent writes survive nested input");for(const auto &p:child)Require(world.GetBlock(p)==8,"child writes survive parent continuation");
      pass("B03",{{"predecessor",3},{"parent_input",parent_footprint},{"child_input",child_footprint},{"numeric_union",8},{"actual_columns",8}});

      {auto unmeasured=m.BeginTerrainProducerInput(Kind::PublicEdit);Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"unmeasured active producer cannot claim numeric ceiling");world.SetBlock({input[0].x,17,input[0].z},8);}
      Require(m.GetResidentTerrainColumnCount()==8,"unmeasured vertical writer adds no horizontal owner");upper(8);
      const glm::ivec3 raw(4097,1,1);world.SetBlock(raw,8);
      Require(world.GetBlock(raw)==8&&!m.ReadTerrainAdmittedColumnSource().ColumnsUpper()&&m.ReadTerrainCreationSource().ColumnsUpper(),"unscoped cold data preserved with numeric rejection");
      {auto scope=m.BeginTerrainProducerInput(Kind::PublicEdit,uint64_t{1});Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"later census cannot repair missing input history");}
      world.Clear();upper(0);
      pass("B04",{{"unmeasured_active_rejected",true},{"vertical_scope_restores_bound",8},{"unscoped_data_preserved",true},{"unknown_sticky_until_actual_clear",true}});

      bool rejected_before_allocation=false;m.SetBeforeChunkAllocationFn([&]{rejected_before_allocation=!m.ReadTerrainAdmittedColumnSource().ColumnsUpper();});
      {auto scope=m.BeginTerrainProducerInput(Kind::PublicEdit,uint64_t{0});world.SetBlock({1,1,1},8);}
      m.SetBeforeChunkAllocationFn({});Require(rejected_before_allocation&&world.GetBlock({1,1,1})==8&&m.GetResidentTerrainColumnCount()==1&&!m.ReadTerrainAdmittedColumnSource().ColumnsUpper()&&m.ReadTerrainCreationSource().ProducerContextComplete(),"underdeclared footprint rejects only numeric qualification,not valid data or legacy source");
      world.Clear();upper(0);pass("B05",{{"rejected_before_allocation",rejected_before_allocation},{"valid_data_installed",8},{"legacy_qualitative_source_preserved",true},{"new_admission_quota",false}});

      TerrainAdmittedColumnSource old;
      {auto retired=m.BeginTerrainProducerInput(Kind::PublicEdit,uint64_t{2});world.SetBlock({1,1,1},8);old=upper(2);world.Clear();upper(0);
        {auto current=m.BeginTerrainProducerInput(Kind::Io,uint64_t{1});world.SetBlock({33,1,1},8);}upper(1);}
      Require(m.ReadTerrainCreationSource().producer_kind==Kind::None&&!m.IsTerrainAdmittedColumnSourceCurrent(old),"old scope cannot restore numeric depth or producer into cleared epoch");upper(1);
      TerrainCreationState revision;revision.Revision=UINT64_MAX;{auto scope=revision.BeginProducer(Kind::Io,0,uint64_t{1});Require(!revision.AdmittedColumnsUpper(),"exhausted revision rejects");}revision.Cleared();Require(!revision.AdmittedColumnsUpper(),"clear cannot conceal exhausted revision");
      TerrainCreationState epoch;epoch.Epoch=UINT64_MAX;{auto scope=epoch.BeginProducer(Kind::Io,0,uint64_t{1});epoch.Cleared();}Require(!epoch.AdmittedColumnsUpper()&&epoch.NumericDepth==0,"epoch exhaustion cannot restore or underflow depth");
      TerrainCreationState depth;depth.NumericDepth=TerrainCreationState::DepthMask;{auto scope=depth.BeginProducer(Kind::Io,0,uint64_t{1});}Require(!depth.AdmittedColumnsUpper()&&(depth.NumericDepth&TerrainCreationState::DepthMask)==TerrainCreationState::DepthMask,"depth exhaustion cannot wrap");
      pass("B06",{{"actual_clear_retires_old_scope",true},{"new_epoch_columns",1},{"revision_epoch_depth_exhaustion_rejected",true}});

      world.Clear();{auto scope=m.BeginTerrainProducerInput(Kind::Io,UINT64_MAX);Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"maximum scalar is an unsupported sentinel");}
      {auto scope=m.BeginTerrainProducerInput(Kind::Io,uint64_t{0});Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"zero later input cannot erase overflow");}
      world.Clear();{auto outer=m.BeginTerrainProducerInput(Kind::Io,uint64_t{1});auto inner=m.BeginTerrainProducerInput(Kind::Io,UINT64_MAX-1);Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"nested checked sum rejects exact sentinel");}
      world.Clear();{auto missing=m.BeginTerrainProducerInput(Kind::Io,std::nullopt);Require(!m.ReadTerrainAdmittedColumnSource().ColumnsUpper(),"explicit missing footprint is not known zero");}upper(0);
      const auto actual=upper(0);auto forged=actual;++forged.upper;Require(!m.IsTerrainAdmittedColumnSourceCurrent(forged),"forged numeric value does not bind actual source");
      UBlockWorld foreign;Require(!foreign.GetChunkManager().IsTerrainAdmittedColumnSourceCurrent(actual),"foreign manager cannot bind numeric source");
      TerrainAdmittedColumnSource expired;{UBlockWorld temporary;expired=temporary.GetChunkManager().ReadTerrainAdmittedColumnSource();}Require(expired.creation.clock.expired()&&!expired.ColumnsUpper(),"numeric packet owns no retired manager");
      pass("B07",{{"root_and_nested_overflow_rejected",true},{"maximum_not_supported_saturation",true},{"missing_not_zero",true},{"forged_foreign_expired_rejected",true}});
      const auto layout=ReadTerrainCreatorSourceLayout();
      Require(layout["state_bytes"]==48&&layout["source_bytes"]==72&&layout["record_payload_bytes"]==240&&sizeof(TerrainCreationProducerScope)==24&&sizeof(TerrainAdmittedColumnSource)==80,"priced fixed state extension leaves legacy source,scope and records unchanged");
      out["layout"]=layout;out["admitted_source_bytes"]=sizeof(TerrainAdmittedColumnSource);out["scope_bytes"]=sizeof(TerrainCreationProducerScope);
      pass("B08",{{"fixed_layout_measured",true},{"no_new_heap_queue_quota_or_record_fields",true},{"production_producer_bindings_complete",false}});
      out["status"]="PASS_PREWRITE_NUMERIC_CORE_REAL_PRODUCER_BINDINGS_OPEN";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
