#pragma once
#include "Test/Native/CoordinatorCoverageWriterCases.h"

namespace cutum::coordinator_coverage_writer_fixture
{
using Shared=CoordinatorCoverageWriterProbe;using Json=Shared::Json;
struct Witness
{
  UColumnRecordStore &records;size_t attempts{},nodes{};std::array<size_t,8192> sizes{};
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes==304){const auto s=w->records.ReadBirthSource();if(s.has_last&&!w->records.Find(s.last.column))++w->nodes;}
  }
  struct Scope{explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}};
};
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-coverage-positive-allocation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix==-1,"only registered original coverage positives before frozen physical denials");
    Shared::Regime regime(Shared::RegimeFor(selected));Shared::Native::Deadline deadline;Shared::Fixture f;
    try{Shared::Configure(f,selected);}catch(...){out["setup_state"]=Shared::Report(Shared::Capture(f));out["bootstrap_rounds"]=f.bootstrap_rounds;out["bootstrap_operands"]=f.bootstrap_operands;throw;}
    out["bootstrap_operands"]=f.bootstrap_operands;
    out["before"]=Shared::Report(f.before);out["bootstrap_rounds"]=f.bootstrap_rounds;out["regime"]=f.regime;out["face_toward_publisher"]=f.face;
    out["publisher"]={f.publisher.x,f.publisher.y,f.publisher.z};out["target"]={0,0,0};out["delta"]={f.delta.x,f.delta.y,f.delta.z};
    Witness watch{f.world.GetColumnRecords()};{Witness::Scope observed(watch);Shared::Operation(f);}
    out["attempts"]=watch.attempts;out["record_node_requests"]=watch.nodes;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite complete actual coverage ordinary request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    out["first"]=Shared::Report(f.first);out["after"]=Shared::Report(f.after);out["frame_between"]=f.frame_between;
    out["hot_birth_preserved"]=f.world.GetColumnRecords().ReadBirthSource().Same(f.before_birth);
    Shared::Native::Require(watch.nodes==0&&out["hot_birth_preserved"]&&Shared::OperationComplete(f),"actual original coverage source/hot dominance/neighbor/vertical effect");
    out["consumer"]=Shared::Finish(f);Shared::Native::Require(out["consumer"]["complete"],"actual original current successor or retained unknown/insufficient rejection");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["physical_seconds"]=Shared::Seconds(f);Shared::InTime(f);out["profile"]="flat";
    out["status"]="PASS_MEASURED_ORIGINAL_COVERAGE_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
