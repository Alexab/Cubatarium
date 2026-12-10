#pragma once
#include "Test/Native/CoordinatorPipelineWriterCases.h"

namespace cutum::coordinator_pipeline_writer_fixture
{
using Shared=CoordinatorPipelineWriterProbe;
using Json=Shared::Json;
struct Witness
{
  UWorld &world;UColumnRecordStore &records;UChunkEmergeCoordinator &owner;uint64_t epoch{};
  std::thread::id thread=std::this_thread::get_id();
  std::array<size_t,8192> sizes{};size_t attempts{},foreign{},nodes{};bool semantic{true};
  ColumnRecordProducerKind expected;ColumnRecordBirthCell api;
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(std::this_thread::get_id()!=w->thread){++w->foreign;return;}
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes!=304||w->records.Find({0,0}))return;
    const auto s=w->records.ReadBirthSource();if(!s.has_last||s.last.column!=glm::ivec2(0))return;
    ++w->nodes;const auto &p=s.producer.View();const auto *chunk=w->world.GetBlockWorld().GetChunkManager().GetChunk(p.position);
    w->semantic&=s.Known()&&s.last_producer_valid&&s.ProducerAttemptsUpper().has_value()&&s.last.api==w->api&&p.kind==w->expected&&
      p.world==&w->world&&p.owner==&w->owner&&p.input&&p.position==glm::ivec3(0,-3,0)&&p.items==1&&p.protocol&&p.epoch==w->epoch&&
      p.frame==s.frame&&p.input_revision==s.input_revision&&p.source_revision+1==s.revision&&chunk&&
      p.incarnation==chunk->GetIncarnation()&&p.light_revision==chunk->GetLightFieldRevision();
  }
  struct Scope
  {
    explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-pipeline-positive-allocation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix==-1,"only registered O37/O38 positive measurement before frozen physical denials");
    Shared::Callbacks::Regime regime(false);Shared::Native::Deadline deadline;Shared::Fixture f;
    try{Shared::Configure(f,selected);}catch(...){out["gl"]=f.gl;out["before"]=f.prepared;throw;}
    out["gl"]=f.gl;out["before"]=f.prepared;auto &w=f.physical.world;
    auto &owner=const_cast<UWorldStreaming *>(w.GetStreamingService())->GetEmergeCoordinator();
    Witness watch{w,w.GetColumnRecords(),owner,w.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()};
    watch.expected=Shared::Full(f)?ColumnRecordProducerKind::CoordinatorPublishProgress:ColumnRecordProducerKind::CoordinatorLitCommitted;
    watch.api=Shared::Full(f)?ColumnRecordBirthCell::Publish:ColumnRecordBirthCell::Raw;
    {Witness::Scope observed(watch);Shared::Operation(f);}
    out["operation"]=Shared::Inspect(f);out["operation_kicks"]=f.operation_kicks;out["operation_finishes"]=f.operation_finishes;
    out["source_before_node"]=watch.semantic;out["record_node_requests"]=watch.nodes;out["foreign_requests"]=watch.foreign;out["attempts"]=watch.attempts;
    Shared::Native::Require(watch.attempts<watch.sizes.size(),"finite actual pipeline ordinary request sequence");
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    Shared::Native::Require(!watch.foreign&&watch.semantic&&watch.nodes==size_t(!f.accepted_record)&&Shared::OperationComplete(f,out["operation"]),"actual main-thread pipeline operation/source/normal callback effects");
    out["consumer"]=Shared::Finish(f);Shared::Native::Require(out["consumer"]["complete"],"actual current GPU/CPU physical consumer");
    out["physical_seconds"]=Shared::Seconds(f);out["profile"]=Shared::Full(f)?"full":"flat";
    out["gpu_progress_emitted"]=out["operation"]["progress"].get<unsigned>()>f.before_progress&&f.operation_kicks>0;
    out["status"]="PASS_MEASURED_ORIGINAL_PIPELINE_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
