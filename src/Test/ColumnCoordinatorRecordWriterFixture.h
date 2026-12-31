#pragma once
#include "Test/ColumnFlowRecordWriterFixture.h"
#include "Test/TerrainIoInstallSourceFixture.h"
#include "Test/MemberCallbackStorageFixture.h"
#include "World/Streaming/VisualObligationPolicy.h"

namespace cutum::coordinator_record_writer_fixture
{
struct BirthWitness
{
  UWorld &world;UChunkEmergeCoordinator &coordinator;glm::ivec3 coord;
  std::array<size_t,128> sizes{};size_t attempts{},nodes{};
  bool common{true},semantic{true};
  static inline BirthWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;
    if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;
    ++w->attempts;
    auto &store=w->world.GetColumnRecords();const glm::ivec2 col(w->coord.x,w->coord.z);
    if(bytes!=304||store.Find(col))return;
    const auto source=store.ReadBirthSource();
    if(!source.has_last||source.last.column!=col)return;
    ++w->nodes;
    w->common&=source.Known()&&source.world==&w->world&&source.store==&store&&
        source.last.api==ColumnRecordBirthCell::Raw;
    const auto &p=source.producer.View();
    w->semantic&=source.ProducerAttemptsUpper()==1&&source.last_producer_valid&&
        p.world==&w->world&&p.owner==&w->coordinator&&p.input&&p.position==w->coord;
  }
  struct Scope
  {
    explicit Scope(BirthWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};

inline nlohmann::json RunBaseline()
{
  using Json=nlohmann::json;using Require=CooperativeTerrainLifecycleSourceProbe;
  Json out={{"schema","column-coordinator-birth-baseline-b05.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"B05_complete",false},{"M04_complete",false},
    {"N14_complete",false},{"whole_N_qualified",false}};
  bool all_data=true,all_sources=true;
  try
  {
    for(auto mode:{LightingMode::Full,LightingMode::Flat})
    {
      UWorld world(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(world);
      const glm::ivec3 coord(0,0,0),target(1,1,1),unrelated(1000,1,-1000);
      world.GetBlockWorld().SetBlock(target,8);world.GetBlockWorld().SetBlock(unrelated,8);
      auto settings=world.GetRenderSettings();settings.Lighting=mode;settings.LightingModeExplicit=true;
      settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;world.SetRenderSettings(settings);
      Require::Require(world.GetLightingPipeline().GetMode()==mode,"B05 actual requested baseline pipeline");
      CallbackRootSourceProbe::Install(world);world.SetLightingRelightDeferred(false);
      auto &stream=*const_cast<UWorldStreaming *>(world.GetStreamingService());
      auto &coordinator=stream.GetEmergeCoordinator();auto &cache=world.GetMeshService().GetCache();
      auto &flow=world.GetColumnFlowExecutor();auto &store=world.GetColumnRecords();const glm::ivec2 col(0);
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      Require::Require(store.Size()==0&&!cache.IsSoftDeferHeld(coord)&&flow.Scheduler().LiveCount()==0,
          "B05 actual cold record/hold and inactive scheduler before stored callback");
      BirthWitness watch{world,coordinator,coord};bool held=false;
      {BirthWitness::Scope observed(watch);held=cache.HoldSoftDeferFirstMesh(coord);}
      const auto *record=store.FindFlowIntents(col,epoch);bool data=held&&cache.IsSoftDeferHeld(coord)&&record&&
          world.GetBlockWorld().GetBlock(target)==8&&world.GetBlockWorld().GetBlock(unrelated)==8&&
          !flow.HasTicketForWorld(world,col,ColumnWorkKind::FirstMesh)&&flow.Scheduler().LiveCount()==0;
      if(record)
      {
        for(unsigned k=0;k<4;++k)
        {
          const auto &intent=record->flow_intent[k];const bool first=k==static_cast<unsigned>(ColumnWorkKind::FirstMesh);
          data&=intent.pending==first;
          if(first)data&=intent.cy==coord.y&&intent.priority==100&&!intent.scan_full_focus;
        }
        data&=record->visual_obligation==VisualObligation::SoftDeferOwned&&record->visual_attempt_id!=0&&
            record->visual_deadline_ms>0&&record->flow_intent_generation!=0;
      }
      const auto before=store.ReadBirthSource();const bool repeat=cache.HoldSoftDeferFirstMesh(coord)&&
          store.ReadBirthSource().Same(before)&&cache.GetSoftDeferHeldCount()==1;
      const bool observed=watch.attempts<watch.sizes.size()&&watch.nodes==1&&watch.common;
      Json sizes=Json::array();for(size_t n=0;n<std::min(watch.attempts,watch.sizes.size());++n)sizes.push_back(watch.sizes[n]);
      all_data&=data&&repeat&&observed;all_sources&=watch.semantic;
      out["cases"].push_back({{"profile",mode==LightingMode::Full?"full":"flat"},
        {"actual_stored_callback",true},{"actual_node_requests",watch.nodes},{"ordinary_requests",watch.attempts},
        {"request_sizes",sizes},{"common_source_before_node",watch.common},
        {"semantic_source_before_node",watch.semantic},{"data_hold_and_exact_intent_preserved",data},
        {"same_key_repeat_declares_zero",repeat},{"inactive_world_not_retargeted",flow.Scheduler().LiveCount()==0}});
    }
    out["all_data_and_common_source_passed"]=all_data;out["all_semantic_sources_passed"]=all_sources;
    out["status"]=all_data&&all_sources?"PASS_BASELINE_ONLY_B05_OPEN":"FAIL";
    if(all_data&&!all_sources)out["failure"]="actual E01 coordinator/callback producer missing before record node";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
