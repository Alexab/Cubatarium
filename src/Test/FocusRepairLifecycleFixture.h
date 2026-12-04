#pragma once
#include "Test/Native/FocusRepairLifecycleCases.h"
#include "Test/OrdinaryNewObservation.h"
#ifdef _WIN32
#include <Windows.h>
#endif
#include <cstdio>
#include <exception>

namespace cutum::focus_repair_lifecycle_fixture
{
using Shared=FocusRepairLifecycleCases;
using Native=ColumnRecordNativeWriterProbe;
using Json=nlohmann::json;
struct TerminalDiagnostic
{
  static inline void *refusal_frames[48]{};
  static inline unsigned refusal_count{};
  std::terminate_handler previous{std::set_terminate([]{
    std::fprintf(stderr,"G03 terminate attempts=%zu refusals=%zu active=%d\n",observation::State.attempts,observation::State.refusals,int(observation::State.active));
    try{if(const auto e=std::current_exception())std::rethrow_exception(e);}
    catch(const std::exception &e){std::fprintf(stderr,"G03 terminal exception=%s\n",e.what());}catch(...){std::fputs("G03 nonstandard terminal exception\n",stderr);}
#ifdef _WIN32
    std::fprintf(stderr,"G03 image_base=%p\n",GetModuleHandleW(nullptr));
    for(unsigned n=0;n<refusal_count;++n)std::fprintf(stderr,"G03 refusal_frame[%u]=%p\n",n,refusal_frames[n]);
    void *frames[48]{};const auto count=CaptureStackBackTrace(0,48,frames,nullptr);
    for(unsigned n=0;n<count;++n)std::fprintf(stderr,"G03 terminate_frame[%u]=%p\n",n,frames[n]);
#endif
    std::fflush(stderr);std::_Exit(86);
  })};
  ~TerminalDiagnostic(){std::set_terminate(previous);}
};
struct Watch
{
  Shared::Fixture &fixture;std::array<size_t,64> sizes{};size_t attempts{},node_requests{};bool source_before{true};
  static inline Watch *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
#ifdef _WIN32
    if(observation::State.active&&observation::State.attempts>=observation::State.fail_after&&!TerminalDiagnostic::refusal_count)
      TerminalDiagnostic::refusal_count=CaptureStackBackTrace(0,48,TerminalDiagnostic::refusal_frames,nullptr);
#endif
    auto &p=w->fixture.physical;auto &world=p.world;const auto &store=world.GetColumnRecords();const auto source=store.ReadBirthSource();
    if(bytes==304&&!store.Find({0,0})&&source.has_last&&source.last.column==glm::ivec2(0)&&source.last.api==ColumnRecordBirthCell::Raw&&source.last_producer_valid)
    {
      ++w->node_requests;const auto &origin=source.producer.View();const auto *chunk=world.GetBlockWorld().GetChunkManager().GetChunk(p.coord);
      w->source_before&=source.Known()&&source.ProducerAttemptsUpper().has_value()&&origin.kind==ColumnRecordProducerKind::WorldFocusRepair&&
        origin.world==&world&&origin.owner==&world.GetMeshService()&&origin.input&&origin.position==p.coord&&origin.light_revision==p.current_light&&
        chunk&&origin.incarnation==chunk->GetIncarnation()&&origin.epoch==world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()&&
        origin.frame==world.GetStreamingFrameEpoch()&&origin.input_revision==source.input_revision&&origin.source_revision+1==source.revision&&
        origin.items==1&&origin.protocol==p.current_light&&origin.min_y==-48&&origin.max_y==-33;
      if(origin.kind==ColumnRecordProducerKind::WorldFocusRepair&&origin.input)
      {
        const auto &probe=*static_cast<const UChunkMeshCache::LitApplyMeshProbe *>(origin.input);
        w->source_before&=probe.has_drawable&&probe.fully_dark&&probe.meshed_light_rev==p.published_light&&p.current_light>p.published_light;
      }
    }
  }
  struct Scope{explicit Scope(Watch &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}};
};
inline Json Run(const std::string &kind,const std::string &profile,int prefix)
{
  Json out={{"schema","b03-real-focus-cold-lifecycle-prefix.v1"},{"status","FAIL"},{"case",kind},{"profile",profile},{"prefix",prefix},
    {"G03_complete",false},{"C03_complete",false},{"B03_complete",false}};
  try
  {
    TerminalDiagnostic diagnostic;
    Native::Require((profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"finite focus case/profile/cutoff");
    Native::Deadline deadline;Shared::Fixture fixture;
    try{Shared::Configure(fixture,kind,profile=="full"?LightingMode::Full:LightingMode::Flat);}
    catch(...){out["physical_setup"]=fixture.physical_setup;out["lifecycle_trace"]=fixture.lifecycle_trace;throw;}
    out["lifecycle_trace"]=fixture.lifecycle_trace;
    out["physical_setup"]=fixture.physical_setup;Watch watch{fixture};int admitted=0;bool propagated=false;size_t attempts{},refusals{};
    if(prefix<0){Watch::Scope observed(watch);admitted=Shared::Operation(fixture);attempts=watch.attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{admitted=Shared::Operation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["record_node_requests"]=watch.node_requests;out["source_before_node"]=watch.source_before;out["after_operation"]=Shared::Inspect(fixture,admitted);
    if(prefix<0)
    {
      Native::Require(attempts<64,"finite original focus allocation membership");Json sizes=Json::array();for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
      Native::Require(watch.node_requests==(profile=="full"?1:0),"actual profile-specific cold node boundary");
    }
    else Native::Require(refusals>0&&attempts>=static_cast<size_t>(prefix+1),"real original focus cutoff reached");
    const auto birth=fixture.physical.world.GetColumnRecords().ReadBirthSource();const int repeated=Shared::Operation(fixture);
    out["same_input_retry"]=Shared::Inspect(fixture,repeated);
    const auto accepted=fixture.physical.world.GetColumnRecords().ReadBirthSource();const int equivalent=Shared::Operation(fixture);
    out["equivalent_key"]=Shared::Inspect(fixture,equivalent);out["equivalent_birth_unchanged"]=fixture.physical.world.GetColumnRecords().ReadBirthSource().Same(accepted);
    if(prefix<0)Native::Require(accepted.Same(birth),"successful equivalent call declares0");
    Native::Require(watch.source_before&&out["after_operation"]["data_preserved"]&&out["after_operation"]["predecessor_preserved"]&&out["same_input_retry"]["complete"]&&out["equivalent_key"]["complete"]&&out["equivalent_birth_unchanged"],"actual cold source/refusal/predecessor/identical retry");
    auto &world=fixture.physical.world;auto &store=world.GetColumnRecords();const auto before=store.ReadBirthSource();const auto clock=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();const auto strong=clock.use_count();bool passive=true;size_t queries=SIZE_MAX;
    {observation::Scope denied(0);for(int n=0;n<8;++n){const auto s=store.ReadBirthSource();passive&=s.Same(before)&&store.IsProducerSourceCurrent(s)&&clock.use_count()==strong;}queries=observation::Snapshot().attempts;}
    out["passive_requests"]=queries;out["passive_source_and_strong_owners_unchanged"]=passive;Native::Require(passive&&!queries,"eight passive focus source reads allocate0 and preserve strong owners");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"],"actual focus current successor");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_REAL_COLD_FOCUS_LIFECYCLE_REQUIRES_NATIVE_AND_COMMITTED_G03";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
