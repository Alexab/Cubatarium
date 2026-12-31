#pragma once
#include "Test/WorldStorageLayout.h"
#include "Test/ColumnFlowSourceContextFixture.h"
#include <type_traits>

namespace cutum
{
template<class T,class=void> struct RecordSourceHasNodeLayout:std::false_type{};
template<class T> struct RecordSourceHasNodeLayout<T,std::void_t<decltype(std::declval<T>().node_request_bytes)>>:std::true_type{};

inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRecordSourceLifecycle(const std::filesystem::path &report,bool enforce)
{
  (void)report;Json out={{"schema","column-record-source-lifecycle-b06.v1"},{"status","FAIL"},
    {"baseline",!enforce},{"B06_complete",false},{"M04_complete",false},{"N14_complete",false}};
  try
  {
    UWorld world(nullptr,nullptr);TerrainIoInstallSourceProbe::Registry(world);
    const glm::ivec3 data(1000,1,-1000);world.BlockWorld.SetBlock(data,8);
    auto &store=world.ColumnRecords;UColumnFlowExecutor flow;flow.BindDecideWorld(&world);
    ColumnWorkItem item{};item.column={-20,30};item.cy=-3;item.priority=71;item.scan_full_focus=true;
    const auto epoch=world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
    const auto sentinel=store.GetAllocationSnapshot().live_bytes;
    flow.EnqueueForWorld(world,item);
    const auto before=store.ReadBirthSource();const auto bytes=store.GetAllocationSnapshot().live_bytes;
    const auto generation=store.GetFlowIntentGeneration();const auto *record=store.Find(item.column);
    Require(record&&store.IsProducerSourceCurrent(before),"actual initial Flow source and retained record");
    flow.Clear();const auto after=store.ReadBirthSource();
    const auto generation_after_clear=store.GetFlowIntentGeneration();
    const bool clear_old_current=store.IsProducerSourceCurrent(before);
    Require(store.Find(item.column)==record&&store.GetAllocationSnapshot().live_bytes==bytes&&
      world.BlockWorld.GetBlock(data)==8&&store.GetFlowIntentGeneration()>generation&&
      !store.FindFlowIntents(item.column,epoch)&&flow.Scheduler().LiveCount()==0,
      "actual Flow clear invalidates executable intents and retains physical record/data");
    flow.BindDecideWorld(&world);auto next=item;next.column={-21,31};flow.EnqueueForWorld(world,next);
    const auto before_retire=store.ReadBirthSource();flow.RetireWorld(&world);
    const bool retire_old_current=store.IsProducerSourceCurrent(before_retire);
    Require(store.Find(next.column)&&!store.FindFlowIntents(next.column,epoch)&&world.BlockWorld.GetBlock(data)==8,
      "actual Flow retirement preserves physical record/data");
    out["flow"]={{"clear_old_source_current",clear_old_current},{"retire_old_source_current",retire_old_current},
      {"revision_before",before.revision},{"revision_after_clear",after.revision},
      {"generation_before",generation},{"generation_after_clear",generation_after_clear},
      {"generation_after_retire",store.GetFlowIntentGeneration()},
      {"physical_record_and_data_retained",true}};
    out["layout"]={{"observed_sentinel",sentinel},{"observed_node",bytes-sentinel},
      {"source_has_node_layout_operand",RecordSourceHasNodeLayout<ColumnRecordBirthSource>::value},
      {"fixed_source",UColumnRecordStore::GetBirthSourceInlineBytes()},
      {"world",sizeof(UWorld)},{"record",sizeof(ColumnRecord)}};
    if(enforce)Require(!clear_old_current&&!retire_old_current&&
      RecordSourceHasNodeLayout<ColumnRecordBirthSource>::value,"B06 currentness and real byte-layout source operand");
    if(enforce)
    {
      Json cases=Json::array(),passive=Json::array();
      const auto pass=[&](const char *id,Json detail){cases.push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
      const auto queries=[&](UColumnRecordStore &s,const char *state){
        const auto initial=s.ReadBirthSource();auto stale=initial;stale.revision=initial.revision==UINT64_MAX?0:initial.revision+1;
        const auto token=initial.clock.lock();const auto refs=token.use_count();bool okay=true;size_t requests;
        {observation::Scope denied(0);for(int n=0;n<8;++n){const auto current=s.ReadBirthSource();
          okay&=current.Same(initial)&&current.NodeBytesUpper()==initial.NodeBytesUpper()&&
            !s.IsBirthSourceCurrent(stale)&&!s.IsProducerSourceCurrent(stale)&&token.use_count()==refs;}
          requests=observation::Snapshot().attempts;}
        Require(okay&&requests==0&&token.use_count()==refs,"B06 eight passive queries allocate0 and preserve strong counts");
        passive.push_back({{"state",state},{"iterations",8},{"ordinary_requests",requests},{"strong_count_preserved",true}});
      };
      queries(store,"active-after-flow-retirement");
      pass("L03",out["flow"]);
      const auto before_erase=store.ReadBirthSource();const auto declarations=before_erase.AttemptsUpper();
      const auto allocation=store.GetAllocationSnapshot().live_bytes;store.Erase(item.column);
      Require(!store.Find(item.column)&&store.GetAllocationSnapshot().live_bytes+304==allocation&&
        store.ReadBirthSource().AttemptsUpper()==declarations&&!store.IsBirthSourceCurrent(before_erase),
        "actual erase retires node but preserves conservative source interval");queries(store,"after-erase");
      flow.BindDecideWorld(&world);flow.EnqueueForWorld(world,item);const auto recreated=store.ReadBirthSource();
      Require(store.Find(item.column)&&recreated.AttemptsUpper()==*declarations+1&&
        recreated.revision>before_erase.revision&&!store.IsProducerSourceCurrent(before_erase)&&world.BlockWorld.GetBlock(data)==8,
        "actual same-key recreation has distinct source and retains voxel data");queries(store,"recreated");
      pass("L01",{{"actual_erase_recreate",true},{"declared_before",*declarations},{"declared_after",*recreated.AttemptsUpper()}});
      flow.Clear();const auto before_clear=store.ReadBirthSource();store.Clear();const auto cleared=store.ReadBirthSource();
      Require(store.Size()==0&&store.GetAllocationSnapshot().live_bytes==304&&cleared.AttemptsUpper()==0&&
        cleared.epoch!=before_clear.epoch&&!store.IsBirthSourceCurrent(before_clear)&&world.BlockWorld.GetBlock(data)==8,
        "actual clear retires nodes before resetting source interval");queries(store,"cleared-empty");
      pass("L02",{{"actual_clear",true},{"sentinel_retained",true},{"voxel_data_retained",true}});
      size_t forged=0;
      const auto reject=[&](ColumnRecordBirthSource value){Require(!store.IsBirthSourceCurrent(value)&&
        !store.IsProducerSourceCurrent(value),"forged B06 source rejected by actual store");++forged;};
      auto changed=cleared;changed.store=&flow;reject(changed);changed=cleared;changed.world=&flow;reject(changed);
      changed=cleared;changed.manager=&flow;reject(changed);changed=cleared;++changed.frame;reject(changed);
      changed=cleared;++changed.input_revision;reject(changed);changed=cleared;++changed.epoch;reject(changed);
      changed=cleared;++changed.revision;reject(changed);changed=cleared;++changed.declarations[0];reject(changed);
      changed=cleared;changed.node_request_bytes=0;Require(changed.Known()&&!changed.NodeBytesUpper(),"missing byte layout is unknown,not supported zero");reject(changed);
      changed=cleared;changed.node_request_bytes=305;Require(!changed.NodeBytesUpper(),"wrong node layout rejects byte qualification");reject(changed);
      world.AdvanceStreamingFrameEpoch();Require(!store.IsBirthSourceCurrent(cleared),"actual frame advance invalidates old snapshot");
      const auto before_input=store.ReadBirthSource();world.BlockWorld.SetBlock(data+glm::ivec3(1,0,0),8);
      Require(!store.IsBirthSourceCurrent(before_input),"actual input revision invalidates old snapshot");
      pass("L06",{{"forged_contexts_rejected",forged},{"actual_frame_input_invalidation",true}});
      const auto native=store.ReadBirthSource();Require(ColumnRecordNativeNodeProfileSupported()&&native.node_request_bytes==304&&native.NodeBytesUpper()==304,
        "actual admitted map node type supplies the source byte operand");
      Require(ColumnRecordNodeRequestBytes<std::pmr::map<uint64_t,int>>()==0&&
        ColumnRecordNodeRequestBytes<std::map<uint64_t,int>>()==0,"different actual node shape/allocator cannot qualify as record layout");
      Require(ColumnRecordNodeProfileAdmitted(true,145,202604L,0,8)&&ColumnRecordNodeProfileAdmitted(true,145,202609L,0,8)&&
        !ColumnRecordNodeProfileAdmitted(false,145,202609L,0,8)&&!ColumnRecordNodeProfileAdmitted(true,144,202609L,0,8)&&
        !ColumnRecordNodeProfileAdmitted(true,145,202701L,0,8)&&!ColumnRecordNodeProfileAdmitted(true,145,202609L,2,8)&&
        !ColumnRecordNodeProfileAdmitted(true,145,202609L,0,4),"explicit supported profile policy rejects all unqualified variants");
      auto overflow=native;overflow.declarations[0]=SIZE_MAX/304;
      Require(overflow.Known()&&!overflow.NodeBytesUpper(),"checked node plus sentinel arithmetic rejects overflow");
      overflow.declarations[0]=UINT64_MAX;overflow.declarations[1]=1;Require(!overflow.Known()&&!overflow.NodeBytesUpper(),"declaration sum never wraps to supported zero");
      pass("L08",{{"actual_node_operand",native.node_request_bytes},{"wrong_actual_shapes_rejected",2},{"profile_policy_negative_variants",5},
        {"current_native_profile_executed",true},{"other_supported_profile_requires_historical_join",true},{"checked_arithmetic",true}});
      const auto root=GetRootStorageLayout();Require(sizeof(ColumnRecord)==240&&sizeof(ColumnFlowIntent)==16&&
        UColumnRecordStore::GetBirthSourceInlineBytes()==344&&root.supported&&root.objects[0]==test::world_layout::World&&root.coallocated[0]==test::world_layout::CoallocatedWorld,
        "B06 snapshot-only byte operand does not grow records,fixed store state or actual world root");
      pass("L09",{{"node",304},{"sentinel",304},{"fixed_source",344},{"world",root.objects[0]},{"coallocated_world",root.coallocated[0]},
        {"record_payload",sizeof(ColumnRecord)},{"new_per_record_fields",0},{"new_fixed_store_fields",0}});
      UColumnRecordStore unbound;queries(unbound,"unbound-empty");unbound.GetOrCreate({1,1});queries(unbound,"unbound-node");
      const auto saved=store.Birth;store.Birth.revision=UINT64_MAX;store.InvalidateFlowIntents();
      Require(store.Birth.revision==UINT64_MAX&&store.Birth.overflow&&!store.ReadBirthSource().Known()&&world.BlockWorld.GetBlock(data)==8,
        "exhausted invalidation source revision saturates without data loss");queries(store,"exhausted-revision");store.Birth=saved;
      const auto before_replace=store.ReadBirthSource();Require(world.TryAbandonTerrainForWorldReplace()&&store.Size()==0&&
        !store.IsBirthSourceCurrent(before_replace)&&!world.BlockWorld.GetChunkManager().GetChunk(
          {FloorDiv(data.x,CHUNK_SIZE),FloorDiv(data.y,CHUNK_SIZE),FloorDiv(data.z,CHUNK_SIZE)}),
        "actual world replacement retirement clears physical data and invalidates source context");queries(store,"after-world-retirement");
      pass("L04",{{"actual_world_replacement_retirement",true},{"old_source_rejected",true}});
      ColumnRecordBirthSource expired;
      {auto owner=std::make_shared<UWorld>(nullptr,nullptr);std::weak_ptr<UWorld> weak=owner;
        expired=owner->GetColumnRecords().ReadBirthSource();owner.reset();Require(weak.expired()&&expired.clock.expired(),"source keeps no strong last world owner");}
      size_t expired_requests;bool dead=true;
      {observation::Scope denied(0);for(int n=0;n<8;++n)dead&=!expired.Known()&&!expired.ProducerAttemptsUpper()&&!expired.NodeBytesUpper();expired_requests=observation::Snapshot().attempts;}
      Require(dead&&expired_requests==0,"eight last-owner-expired queries allocate0");
      std::optional<UWorld> replacement;replacement.emplace(nullptr,nullptr);const auto old_source=replacement->GetColumnRecords().ReadBirthSource();
      const auto *address=&*replacement;replacement.reset();replacement.emplace(nullptr,nullptr);
      Require(&*replacement==address&&!replacement->GetColumnRecords().IsBirthSourceCurrent(old_source),"same-address new world rejects old source");replacement.reset();
      pass("L05",{{"last_owner_destroyed",true},{"expired_query_requests",expired_requests},{"same_address_replacement_rejected",true}});
      pass("L07",{{"actual_query_states",passive},{"expired_queries",8},{"expired_requests",expired_requests}});
      out["cases"]=std::move(cases);
    }
    out["status"]=enforce?"PASS_SCOPED_B06_FLOW_CURRENTNESS_AND_LAYOUT_REQUIRES_FULL_B06":"OBSERVED_B06_BASELINE_NOT_ACCEPTED";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
