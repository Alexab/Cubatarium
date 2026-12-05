#pragma once
#include "Test/Native/RelitTrustedStickyCases.h"
#include "Test/FocusRepairLifecycleFixture.h"

namespace cutum::relit_trusted_sticky_fixture
{
using Shared=RelitTrustedStickyCases;using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
struct Watch
{
  std::array<size_t,64> sizes{};size_t attempts{};static inline Watch *Active{};
  static void Observe(size_t bytes) noexcept
  {if(auto *w=Active){if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;}}
  struct Scope{explicit Scope(Watch &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){Active=nullptr;observation::BeforeAttempt=nullptr;}};
};
struct SetupBirthWatch
{
  UWorld &world;Json &trace;uint64_t revision{};std::array<unsigned,16> cells{};std::array<unsigned,16> kinds{};std::array<glm::ivec2,16> columns{};size_t count{};
  static inline SetupBirthWatch *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w||bytes!=304)return;const auto &store=w->world.GetColumnRecords();
    const auto source=store.ReadBirthSource();if(!source.has_last||store.Find(source.last.column)||source.revision<=w->revision)return;
    w->revision=source.revision;if(w->count<w->cells.size()){w->cells[w->count]=static_cast<unsigned>(source.last.api);w->kinds[w->count]=static_cast<unsigned>(source.producer.View().kind);w->columns[w->count]=source.last.column;++w->count;}
  }
  explicit SetupBirthWatch(UWorld &w,Json &out):world(w),trace(out){Active=this;observation::BeforeAttempt=Observe;}
  ~SetupBirthWatch()
  {
    Active=nullptr;observation::BeforeAttempt=nullptr;Json rows=Json::array();
    for(size_t n=0;n<count;++n)rows.push_back({{"store_api_cell",cells[n]},{"semantic_producer_kind",kinds[n]},{"column",{columns[n].x,columns[n].y}}});
    trace["actual_setup_before_node_cells"]=std::move(rows);
  }
};
inline Json Run(const std::string &path,const std::string &profile,int prefix,const std::filesystem::path &report)
{
  Json out={{"schema","b03-real-trusted-sticky-prefix.v1"},{"status","FAIL"},{"path",path},{"profile",profile},{"prefix",prefix},
    {"C04_complete",false},{"C06_complete",false},{"B03_complete",false},{"setup_trace",Json::object()}};
  const auto started=std::chrono::steady_clock::now();
  try
  {
    Native::Require((profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"finite trusted sticky profile/cutoff");
    Native::Deadline deadline;Shared::Fixture fixture;
    {SetupBirthWatch setup_watch(fixture.physical.world,out["setup_trace"]);
      Shared::Configure(fixture,path,profile=="full"?LightingMode::Full:LightingMode::Flat,
        std::filesystem::path(report.string()+".data"),out["setup_trace"]);}
    out["physical_setup"]=fixture.setup;Watch watch;size_t attempts{},refusals{};bool propagated=false;
    if(prefix<0){Watch::Scope observed(watch);Shared::Operation(fixture);attempts=watch.attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{Shared::Operation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["after_operation"]=Shared::Inspect(fixture);
    if(prefix<0)
    {
      Native::Require(attempts<64,"finite original trusted sticky allocation membership");Json sizes=Json::array();
      for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    }
    else Native::Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"actual original trusted sticky refusal reached");
    auto &store=fixture.physical.world.GetColumnRecords();const auto after=store.ReadBirthSource();
    Shared::Operation(fixture);out["same_input_retry"]=Shared::Inspect(fixture);
    const auto accepted=store.ReadBirthSource();Shared::Operation(fixture);out["equivalent_key"]=Shared::Inspect(fixture);
    out["equivalent_birth_unchanged"]=store.ReadBirthSource().Same(accepted);
    if(prefix<0)Native::Require(after.Same(accepted),"actual hot trusted sticky projection declares0");
    Native::Require(out["after_operation"]["data_preserved"]&&out["after_operation"]["predecessor_preserved"]&&
      out["after_operation"]["accepted_owner_preserved"]&&out["same_input_retry"]["complete"]&&out["equivalent_key"]["complete"]&&
      out["equivalent_birth_unchanged"],"actual trusted sticky retained work/data/predecessor and identical retry");
    const auto source=store.ReadBirthSource();const auto clock=fixture.physical.world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
    const auto strong=clock.use_count();const auto before_query=observation::Snapshot();bool passive=true;
    const bool semantic_supported=source.ProducerAttemptsUpper().has_value();
    out["whole_store_semantic_source_supported"]=semantic_supported;
    // Other open writer families may have declared an explicit unknown. A
    // passive query must preserve that unknown,never turn it into zero.
    {focus_repair_lifecycle_fixture::PassiveRefusalScope denied;for(int n=0;n<8;++n){const auto s=store.ReadBirthSource();passive&=s.Same(source)&&s.ProducerAttemptsUpper().has_value()==semantic_supported&&store.IsProducerSourceCurrent(s)==semantic_supported&&clock.use_count()==strong;}}
    const auto after_query=observation::Snapshot();const bool epoch=before_query.epoch?before_query.epoch==after_query.epoch:!before_query.live&&!before_query.blocks&&after_query.epoch==1;
    out["passive_requests"]=after_query.attempts-before_query.attempts;
    out["passive_retained_accounting_unchanged"]=epoch&&before_query.live==after_query.live&&before_query.blocks==after_query.blocks;
    out["passive_source_and_strong_owners_unchanged"]=passive;
    Native::Require(passive&&out["passive_retained_accounting_unchanged"]&&after_query.attempts==before_query.attempts,"actual trusted sticky passive source/owner/accounting proof");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"],"actual trusted sticky current successor and maintenance retirement");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["elapsed_ms"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    Native::Require(double(out["elapsed_ms"])<10000,"original physical completion deadline");
    out["status"]="PASS_REAL_TRUSTED_STICKY_REQUIRES_NATIVE_AND_COMMITTED_C04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
