#pragma once
#include "Test/Native/RelitGpuRepairCases.h"
#include "Test/FocusRepairLifecycleFixture.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"

namespace cutum::relit_gpu_repair_fixture
{
using Shared=RelitGpuRepairCases;using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
struct Watch
{
  Shared::Fixture &fixture;std::thread::id thread=std::this_thread::get_id();std::array<size_t,64> sizes{};
  size_t attempts{},foreign_requests{},node_requests{};bool source_before{true};static inline Watch *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *watch=Active;if(!watch)return;
    if(std::this_thread::get_id()!=watch->thread){++watch->foreign_requests;return;}
    if(watch->attempts<watch->sizes.size())watch->sizes[watch->attempts]=bytes;++watch->attempts;
    auto &p=watch->fixture.scene.physical;auto &world=p.world;const auto &store=world.GetColumnRecords();const auto source=store.ReadBirthSource();
    if(bytes==304&&!store.Find({0,0})&&source.has_last&&source.last.column==glm::ivec2(0))
    {
      ++watch->node_requests;const auto &origin=source.producer.View();ColumnRecordProducerProtocol protocol;
      watch->source_before&=source.Known()&&source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&
        origin.world==&world&&origin.owner==&world.GetMeshService()&&origin.input&&origin.source_revision+1==source.revision;
      if(origin.kind==ColumnRecordProducerKind::RelitSnapshot&&origin.input)
      {
        const auto &input=*static_cast<const ColumnChunkSnapshot *>(origin.input);protocol.Count(1);protocol.Snapshot(input);
        watch->source_before&=watch->fixture.full&&input.coord==p.coord&&input.has_drawable&&input.fully_dark&&origin.position==p.coord;
      }
      else if(origin.kind==ColumnRecordProducerKind::RelitTerminal&&origin.input)
      {
        const auto &input=*static_cast<const LitApplyColumnInput *>(origin.input);protocol=ColumnRecordProducerProtocol::Input(input);
        watch->source_before&=!watch->fixture.full&&input.column==glm::ivec2(0)&&input.relit_chunks.size()==1&&!input.relit_chunks.front().fully_dark;
      }
      else watch->source_before=false;
      watch->source_before&=protocol.known&&protocol.value==origin.protocol&&protocol.items==origin.items;
    }
  }
  struct Scope{explicit Scope(Watch &watch){Active=&watch;observation::BeforeAttempt=Observe;}~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}};
};
inline Json Run(const std::string &kind,const std::string &path,const std::string &profile,int prefix)
{
  Json out={{"schema","b03-real-gpu-repair-prefix.v1"},{"status","FAIL"},{"case",kind},{"path",path},{"profile",profile},{"prefix",prefix},
    {"G05_complete",false},{"C04_complete",false},{"B03_complete",false}};
  const auto started=Shared::Clock::now();
  try
  {
    Native::Require((profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"G05 finite profile and original cutoff");
    Native::Deadline frame;Shared::Fixture fixture;Shared::Configure(fixture,kind,path,profile=="full"?LightingMode::Full:LightingMode::Flat);
    out["physical_setup"]=fixture.setup;out["before"]=fixture.before;Watch watch{fixture};bool propagated=false;size_t refusals=0;
    if(prefix<0){Watch::Scope observed(watch);Shared::Operation(fixture);}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{Shared::Operation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      refusals=observation::Snapshot().refusals;
    }
    out["attempts"]=watch.attempts;out["foreign_requests"]=watch.foreign_requests;out["ordinary_refusals"]=refusals;
    out["bad_alloc_propagated"]=propagated;out["record_node_requests"]=watch.node_requests;out["source_before_node"]=watch.source_before;
    out["after_operation"]=Shared::Inspect(fixture);
    Native::Require(!watch.foreign_requests&&watch.source_before,"G05 actual main-thread operation and typed source boundary");
    if(prefix<0)
    {
      Native::Require(watch.attempts<64,"G05 original operation membership below64");Json sizes=Json::array();
      for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=std::move(sizes);
      Shared::RequirePositive(fixture,out["after_operation"]);
    }
    else Native::Require(refusals>0&&watch.attempts>=size_t(prefix+1),"G05 actual original allocation refusal reached");
    Native::Require(out["after_operation"]["data_and_field_preserved"].get<bool>()&&out["after_operation"]["predecessor_preserved"].get<bool>()&&
      out["after_operation"]["accepted_owner_preserved"].get<bool>(),"G05 refusal preserves actual data publication and owner");
    Shared::Operation(fixture);out["same_input_retry"]=Shared::Inspect(fixture);
    Native::Require(out["same_input_retry"]["complete"].get<bool>(),"G05 same-input retry must satisfy the original operation");
    auto &world=fixture.scene.physical.world;auto &store=world.GetColumnRecords();const auto accepted=store.ReadBirthSource();
    Shared::Operation(fixture);out["equivalent_key"]=Shared::Inspect(fixture);out["equivalent_birth_unchanged"]=store.ReadBirthSource().Same(accepted);
    Native::Require(out["equivalent_key"]["complete"].get<bool>()&&out["equivalent_birth_unchanged"].get<bool>(),"G05 equivalent input retains actual source");
    const auto clock=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();const auto strong=clock.use_count();
    const auto retained_before=observation::Snapshot();bool passive=true;size_t queries=SIZE_MAX;
    {focus_repair_lifecycle_fixture::PassiveRefusalScope denied;for(int n=0;n<8;++n){const auto s=store.ReadBirthSource();passive&=s.Same(accepted)&&store.IsProducerSourceCurrent(s)&&clock.use_count()==strong;}queries=observation::Snapshot().attempts-retained_before.attempts;}
    const auto retained_after=observation::Snapshot();const bool epoch=retained_before.epoch?retained_before.epoch==retained_after.epoch:!retained_before.live&&!retained_before.blocks&&retained_after.epoch==1;
    const bool retained=epoch&&retained_before.live==retained_after.live&&retained_before.blocks==retained_after.blocks;
    out["passive_requests"]=queries;out["passive_source_and_strong_owners_unchanged"]=passive;out["passive_retained_accounting_unchanged"]=retained;
    Native::Require(passive&&retained&&!queries,"G05 passive reads preserve source strong owners and retained accounting with zero requests");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"].get<bool>(),"G05 actual current GPU or Flat consumer");
    out["status"]="PASS_REAL_GPU_REPAIR_REQUIRES_NATIVE_AND_COMMITTED_G05";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  out["elapsed_ms"]=std::chrono::duration<double,std::milli>(Shared::Clock::now()-started).count();return out;
}
}
