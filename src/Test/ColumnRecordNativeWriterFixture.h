#pragma once
#include "Test/ColumnRecordWriterProvenanceFixture.h"
#include "Test/Native/ColumnRecordWriterCases.h"

namespace cutum
{
struct NativeRecordAllocationWitness
{
  ColumnRecordNativeWriterProbe::Fixture &fixture;
  std::array<size_t,64> sizes{};size_t attempts{},node_requests{};bool source_before{true};
  static inline NativeRecordAllocationWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    auto &world=w->fixture.world;auto &store=world.GetColumnRecords();const auto source=store.ReadBirthSource();
    if(bytes==304&&source.has_last&&source.last.column==glm::ivec2(0)&&!store.Find({0,0}))
    {
      ++w->node_requests;const auto &origin=source.producer.View();
      w->source_before&=source.last_producer_valid&&source.Known()&&source.ProducerAttemptsUpper().has_value()&&
        source.last.api==ColumnRecordBirthCell::Raw&&origin.kind==ColumnRecordProducerKind::WorldSettledRepair&&
        origin.world==&world&&origin.owner==&world.GetMeshService()&&origin.input==world.GetBlockWorld().GetChunkManager().GetChunk(w->fixture.coord)&&
        origin.position==w->fixture.coord&&origin.light_revision==w->fixture.current_light&&origin.source_revision+1==source.revision;
    }
  }
  struct Scope
  {
    explicit Scope(NativeRecordAllocationWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunNativeRecordWriter(const std::filesystem::path &report,const std::string &kind,const std::string &profile,int prefix)
{
  (void)report;using Native=ColumnRecordNativeWriterProbe;using Watch=NativeRecordAllocationWitness;
  if(kind!="settled")return RunEnclosureRecordWriter(kind,profile,prefix);
  Json out={{"schema","b03-real-gl-writer-prefix.v1"},{"status","FAIL"},{"case",kind},{"profile",profile},{"prefix",prefix},
    {"C03_complete",false},{"B03_complete",false},{"M04_complete",false},{"N14_complete",false}};
  try
  {
    Require(kind=="settled"&&(profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"finite B03 GL writer case/profile/prefix");
    Native::Deadline deadline;Native::Fixture fixture;Native::Configure(fixture,profile=="full"?LightingMode::Full:LightingMode::Flat);
    Watch watch{fixture};bool result=false,propagated=false;size_t refusals=0,attempts=0;
    if(prefix<0){Watch::Scope observed(watch);result=Native::Operation(fixture);attempts=watch.attempts;}
    else
    {
      observation::Scope deny(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{result=Native::Operation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["record_node_requests"]=watch.node_requests;out["source_before_node"]=watch.source_before;
    out["after_operation"]=Native::Inspect(fixture,result);
    if(prefix<0)
    {
      Require(attempts<64,"finite observed native writer allocation membership");Json sizes=Json::array();for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    }
    else Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"real original writer allocation cutoff reached");
    const bool repeated=Native::Operation(fixture);out["same_input_retry"]=Native::Inspect(fixture,repeated);
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    Require(watch.source_before&&out["after_operation"]["data_preserved"]&&out["after_operation"]["predecessor_preserved"]&&out["same_input_retry"]["complete"],"actual settled writer refusal retains data/predecessor and identical retry completes");
    out["consumer"]=Native::Finish(fixture);Require(out["consumer"]["complete"],"actual current publication consumes settled writer");
    out["status"]="PASS_FOCUSED_REAL_GL_SETTLED_CASE_REQUIRES_FULL_B03_MATRIX";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}

struct EnclosureRecordAllocationWitness
{
  ColumnRecordNativeWriterProbe::Enclosure &fixture;
  std::array<size_t,64> sizes{};size_t attempts{},node_requests{};bool source_before{true};
  static inline EnclosureRecordAllocationWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    auto &world=w->fixture.world;auto &store=world.GetColumnRecords();const auto source=store.ReadBirthSource();
    if(bytes==304&&source.has_last&&source.last.column==glm::ivec2(0)&&!store.Find({0,0}))
    {
      ++w->node_requests;const auto &origin=source.producer.View();
      w->source_before&=source.last_producer_valid&&source.Known()&&source.ProducerAttemptsUpper().has_value()&&
        source.last.api==ColumnRecordBirthCell::Raw&&origin.kind==ColumnRecordNativeWriterProbe::EnclosureOrigin(w->fixture)&&
        origin.world==&world&&origin.owner==&world.GetMeshService()&&origin.input&&origin.position==ColumnRecordNativeWriterProbe::EnclosureSourcePosition(w->fixture)&&
        origin.light_revision==(origin.kind==ColumnRecordProducerKind::RelitTerminal?0:w->fixture.current_light)&&origin.source_revision+1==source.revision;
      if(origin.kind==ColumnRecordProducerKind::RelitTerminal&&origin.input)
      {
        const auto &input=*static_cast<const LitApplyColumnInput *>(origin.input);
        w->source_before&=input.column==glm::ivec2(0)&&input.relit_chunks.size()==1&&input.relit_chunks.front().coord==w->fixture.coord&&input.relit_chunks.front().light_field_rev==w->fixture.current_light;
      }
      else if(origin.kind==ColumnRecordProducerKind::RelitSnapshot&&origin.input)
      {
        const auto &input=*static_cast<const ColumnChunkSnapshot *>(origin.input);
        w->source_before&=input.coord==w->fixture.coord&&input.light_field_rev==w->fixture.current_light&&input.fully_dark&&input.has_drawable;
      }
    }
  }
  struct Scope
  {
    explicit Scope(EnclosureRecordAllocationWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunEnclosureRecordWriter(const std::string &kind,const std::string &profile,int prefix)
{
  using Native=ColumnRecordNativeWriterProbe;using Watch=EnclosureRecordAllocationWitness;
  Json out={{"schema","b03-real-gl-enclosure-prefix.v1"},{"status","FAIL"},{"case",kind},{"profile",profile},{"prefix",prefix},
    {"G03_complete",false},{"G04_complete",false},{"C03_complete",false},{"B03_complete",false}};
  try
  {
    Require((profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"finite B03 enclosure profile/prefix");
    Native::Deadline deadline;Native::Enclosure fixture;Native::ConfigureEnclosure(fixture,kind,profile=="full"?LightingMode::Full:LightingMode::Flat,out["physical_setup"]);
    Watch watch{fixture};int result=0;bool propagated=false;size_t refusals=0,attempts=0;
    if(prefix<0){Watch::Scope observed(watch);result=Native::EnclosureOperation(fixture);attempts=watch.attempts;}
    else
    {
      observation::Scope deny(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{result=Native::EnclosureOperation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;out["record_node_requests"]=watch.node_requests;out["source_before_node"]=watch.source_before;
    out["after_operation"]=Native::InspectEnclosure(fixture,result);
    if(prefix<0){Require(attempts<64,"finite original enclosure allocation membership");Json sizes=Json::array();for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;}
    else Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"real original enclosure cutoff reached");
    const int repeated=Native::EnclosureOperation(fixture);out["same_input_retry"]=Native::InspectEnclosure(fixture,repeated);
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    Require(watch.source_before&&out["after_operation"]["data_preserved"]&&out["after_operation"]["predecessor_preserved"]&&out["same_input_retry"]["complete"],"actual enclosure source/data/predecessor/same-input retry");
    out["consumer"]=Native::FinishEnclosure(fixture);Require(out["consumer"]["complete"],"actual enclosure current successor");
    out["status"]="PASS_ACTUAL_ENCLOSURE_CASE_REQUIRES_FULL_G03_G04_NATIVE_MATRIX";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
