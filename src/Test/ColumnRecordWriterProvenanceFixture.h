#pragma once
#include "Test/ColumnRecordWorldWritersFixture.h"

namespace cutum
{
struct ColumnRecordProducerAllocationWitness
{
  UWorld &world;glm::ivec3 ground;const void *owner{};uint64_t prior_revision{};
  size_t seen{};bool actual_input{true},semantic_source{true};
  static inline ColumnRecordProducerAllocationWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w||bytes!=304)return;
    auto &store=w->world.GetColumnRecords();const glm::ivec2 key(w->ground.x,w->ground.z);
    if(store.Find(key))return;
    ++w->seen;const auto s=store.ReadBirthSource();const auto &p=s.producer.View();
    w->actual_input&=s.Known()&&s.world==&w->world&&s.last.column==key&&s.last.api==ColumnRecordBirthCell::Emerge&&
      s.last.value==static_cast<int>(ColumnEmergeState::Lighting)&&s.revision==w->prior_revision+1;
    w->semantic_source&=s.TypedNodesUpper()==1&&s.AdmissionBytesUpper()==608&&
      s.last_producer_valid&&s.producer_declarations==1&&s.ProducerAttemptsUpper()==1&&
      p.kind==ColumnRecordProducerKind::WorldEmerge&&p.world==&w->world&&p.owner==w->owner&&p.input&&p.position==w->ground&&
      p.protocol==static_cast<uint64_t>(ColumnEmergeState::Lighting)&&p.items==1&&p.source_revision==w->prior_revision&&
      p.frame==s.frame&&p.input_revision==s.input_revision&&!p.clock.owner_before(s.clock)&&!s.clock.owner_before(p.clock);
  }
  struct Scope
  {
    explicit Scope(ColumnRecordProducerAllocationWitness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){Active=nullptr;observation::BeforeAttempt=nullptr;}
  };
};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRecordWriterProvenance(const std::filesystem::path &report)
{
  (void)report;using Watch=ColumnRecordProducerAllocationWitness;
  Json out={{"schema","column-record-writer-provenance-b03.v1"},{"status","FAIL"},{"cases",Json::array()},
    {"B03_complete",false},{"M04_complete",false},{"N14_complete",false},{"whole_N_qualified",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    const glm::ivec3 ground(-20,0,30),data(1000,1,-1000);const glm::ivec2 key(ground.x,ground.z);
    UWorld world(nullptr,nullptr);world.BlockWorld.SetBlock(data,8);auto &store=world.ColumnRecords;
    const auto empty=store.ReadBirthSource();Require(empty.ProducerAttemptsUpper()==0&&store.IsProducerSourceCurrent(empty),"actual empty bound semantic contribution");
    Watch watch{world,ground,&world.ColumnEmergeStates,empty.revision};
    {Watch::Scope observed(watch);world.SetColumnEmergeState(ground,ColumnEmergeState::Lighting);}
    const auto born=store.ReadBirthSource();const auto *record=store.Find(key);
    const std::array<bool,3> boundary{world.BlockWorld.GetBlock(data)==8&&record&&record->emerge==ColumnEmergeState::Lighting&&world.GetColumnEmergeState(ground)==ColumnEmergeState::Lighting,
      watch.seen==1&&watch.actual_input&&store.Size()==1&&store.GetAllocationSnapshot().live_bytes==608,
      watch.semantic_source&&born.ProducerAttemptsUpper()==1&&store.IsProducerSourceCurrent(born)};
    out["boundary_checks"]=boundary;out["boundary_data_preserved"]=boundary[0];
    Require(boundary==std::array<bool,3>{true,true,true},"actual World producer provenance before node allocation");
    pass("P1",{{"source_before_node",true},{"node_requests",watch.seen},{"producer_declarations",1},{"physical_nodes",1},{"node_and_sentinel_bytes",608}});

    size_t noop_requests=SIZE_MAX;const auto denied=world.PhysicsTelemetryData.ColumnBumpDenied;
    {observation::Scope refuse(0);world.SetColumnEmergeState(ground,ColumnEmergeState::Lighting);world.SetColumnEmergeState(ground,ColumnEmergeState::Generating);noop_requests=observation::Snapshot().attempts;}
    Require(!noop_requests&&store.ReadBirthSource().Same(born)&&world.GetColumnEmergeState(ground)==ColumnEmergeState::Lighting&&world.PhysicsTelemetryData.ColumnBumpDenied==denied+1,"actual same-state and Denied calls create no declaration/allocation");
    world.SetColumnEmergeState(ground,ColumnEmergeState::RenderReady);const auto ready=store.ReadBirthSource();
    {observation::Scope refuse(0);world.SetColumnEmergeState(ground,ColumnEmergeState::LitReady);noop_requests+=observation::Snapshot().attempts;}
    Require(!noop_requests&&ready.Same(store.ReadBirthSource())&&store.Find(key)->emerge==ColumnEmergeState::RenderReady&&store.Find(key)->inflight_job==0,"actual RenderReady hot projection and late LitReady no-op");
    UWorld pending(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(pending);pending.NotePendingLightBeforeMesh(ground,-64,-17,"b03-provenance-pending");
    const auto pending_source=pending.ColumnRecords.ReadBirthSource();Require(pending_source.last_producer_valid&&pending_source.producer.View().kind==ColumnRecordProducerKind::WorldEmerge&&pending_source.ProducerAttemptsUpper()==1&&pending.PendingLightBeforeMesh.at(key).Contains(-4),"actual pending range uses its real dominant Emerge birth,hot pending projection adds no node/declaration");

    UWorld foreign(nullptr,nullptr);foreign.SetColumnEmergeState(ground,ColumnEmergeState::Lighting);const auto foreign_source=foreign.ColumnRecords.ReadBirthSource();
    UWorld receiver(nullptr,nullptr);receiver.ColumnRecords.SetEmerge(key,ColumnEmergeState::Lighting,foreign_source.producer);
    Require(receiver.ColumnRecords.ReadBirthSource().Known()&&!receiver.ColumnRecords.ReadBirthSource().ProducerAttemptsUpper()&&receiver.ColumnRecords.Find(key),"real foreign producer cannot classify receiver birth or discard its record");
    world.ClearColumnEmergeState(key);store.SetEmerge(key,ColumnEmergeState::Lighting,born.producer);const auto reused=store.ReadBirthSource();
    Require(reused.Known()&&!reused.last_producer_valid&&!reused.ProducerAttemptsUpper()&&reused.producer_declarations==1&&reused.AttemptsUpper()==2&&world.BlockWorld.GetBlock(data)==8,"same key/frame old immutable producer fails actual declaration revision after erase");
    UWorld direct(nullptr,nullptr);direct.ColumnRecords.GetOrCreate(key);Require(direct.ColumnRecords.ReadBirthSource().Known()&&!direct.ColumnRecords.ReadBirthSource().ProducerAttemptsUpper(),"default/direct ingress remains explicit unknown semantic source");
    auto forged=pending_source;forged.producer=foreign_source.producer;Require(!pending.ColumnRecords.IsProducerSourceCurrent(forged),"foreign last producer snapshot cannot be current");
    pass("P2",{{"actual_noop_denied_requests",noop_requests},{"pending_dominant_emerge_birth",true},{"render_ready_hot_projection",true},{"foreign_rejected",true},{"same_key_revision_reuse_rejected",true},{"direct_unknown",true},{"data_preserved",true}});

    const auto queries=[&](UWorld &w,bool known){const auto before=w.ColumnRecords.ReadBirthSource();auto stale=before;++stale.revision;const auto clock=w.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();bool okay=true;size_t attempts=SIZE_MAX;
      {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=w.ColumnRecords.ReadBirthSource();okay&=s.Same(before)&&s.ProducerAttemptsUpper().has_value()==known&&w.ColumnRecords.IsProducerSourceCurrent(s)==known&&!w.ColumnRecords.IsProducerSourceCurrent(stale)&&clock.use_count()==refs;}attempts=observation::Snapshot().attempts;}
      Require(okay&&!attempts&&clock.use_count()==refs,"eight passive semantic queries allocate0 and preserve strong owners");return attempts;};
    UWorld fresh(nullptr,nullptr);const auto active=queries(pending,true),unknown=queries(world,false),empty_queries=queries(fresh,true);const auto root=GetRootStorageLayout();const auto fixed=UColumnRecordStore::GetBirthSourceInlineBytes();
    Require(root.supported&&root.objects[0]==19728+fixed&&root.coallocated[0]==19744+fixed,"all fixed producer bytes priced in actual world/root coallocation");
    pass("P3",{{"queries_per_state",8},{"active_requests",active},{"unknown_requests",unknown},{"empty_requests",empty_queries},{"fixed_store_source_bytes",fixed},{"world_bytes",root.objects[0]},{"world_coallocated_bytes",root.coallocated[0]},{"record_node_bytes",304},{"record_sentinel_bytes",304},{"new_per_record_fields",0},{"new_heap_owners",0}});
    out["status"]="PASS_FOCUSED_WORLD_PRODUCER_SOURCE_REQUIRES_FULL_B03_NATIVE_AND_COMMITTED_WITNESS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
