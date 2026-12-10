#pragma once
#include "Test/Native/CoordinatorPhysicalWriterCases.h"

namespace cutum::coordinator_physical_writer_fixture
{
using Shared=CoordinatorPhysicalWriterProbe;
using Json=nlohmann::json;
struct Witness
{
  UWorld &world;UColumnRecordStore &records;
  std::array<size_t,8192> sizes{};size_t attempts{},nodes{};bool semantic{true};
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes!=304)return;
    const auto source=w->records.ReadBirthSource();
    if(!source.has_last||w->records.Find(source.last.column))return;
    ++w->nodes;const auto &p=source.producer.View();
    w->semantic&=source.Known()&&source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&p.world==&w->world&&p.input&&p.owner&&p.items&&p.source_revision+1==source.revision;
  }
  struct Scope
  {
    explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-physical-allocation-operation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix==-1,"only original physical positive measurement;refusals await frozen membership");
    Shared::Regime regime(selected==5||selected==6);Shared::Native::Deadline deadline;Shared::Fixture f;Shared::Configure(f,selected);
    auto &world=f.physical.world;Witness watch{world,world.GetColumnRecords()};bool propagated=false;size_t attempts{},refusals{};
    if(prefix<0){Witness::Scope observed(watch);Shared::Operation(f);attempts=watch.attempts;}
    else
    {
      {observation::Scope denied(static_cast<size_t>(prefix));Witness::Scope observed(watch);try{Shared::Operation(f);}catch(const std::bad_alloc &){propagated=true;}}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    out["operation"]=Shared::Inspect(f);out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["source_before_node"]=watch.semantic;out["record_node_requests"]=watch.nodes;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite measured physical request sequence");
    Json sizes=Json::array();if(prefix<0)for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    // Positive measurement must finish before original refusal membership is
    // registered. Refusal acceptance will additionally inspect retained debt.
    Shared::Native::Require(prefix<0,"original measured physical refusal contract not yet registered");
    Shared::Native::Require(watch.semantic&&out["operation"]["complete"],"actual original physical positive/source");
    out["consumer"]=Shared::Finish(f);Shared::Native::Require(out["consumer"]["complete"],"actual current physical successor");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    Shared::Native::Require(caps.ProbeCompleted&&!caps.GlVersion.empty(),"actual queried GL driver");
    out["status"]="PASS_MEASURED_ORIGINAL_PHYSICAL_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
