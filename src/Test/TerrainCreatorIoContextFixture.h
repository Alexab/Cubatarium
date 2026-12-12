#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"

namespace cutum
{
struct TerrainSyncAirAllocationBoundary
{
  inline static thread_local UChunkManager *Manager{};
  inline static thread_local glm::ivec3 Coord{};
  inline static thread_local bool Seen{},Good{},Reading{};
  inline static thread_local size_t NestedRequests{};
  static void Observe(size_t) noexcept
  {
    if(Reading){++NestedRequests;return;}
    if(!Manager||Seen)return;
    Reading=true;const auto s=Manager->ReadTerrainCreationSource();
    if(s.declarations[1]&&!Manager->HasLoadedAirSlice(Coord))
    {Seen=true;Good=s.producer_kind==TerrainCreationProducerKind::Io&&s.ProducerContextComplete()&&Manager->IsTerrainCreationSourceCurrent(s);}
    Reading=false;
  }
};
inline nlohmann::json TerrainIoInstallSourceProbe::RunCreatorIoSync(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C05_complete",false}};TerrainPublicEditContext context;
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  using Kind=TerrainCreationProducerKind;using Probe=TerrainCreatorGenerationContextProbe;
  try
  {
    context.Init();Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual synchronous IO content");
    const auto root=std::filesystem::path(report.string()+".data");const glm::ivec3 coord(-7,0,5),cell=coord*CHUNK_SIZE+glm::ivec3(1);
    const auto prepare=[&](UWorld &w,const char *label){Probe::Prepare(w,root/label,coord);Require(!w.GetProceduralSettings().AsyncChunkIo,"actual synchronous setting");};
    const auto save=[&](UWorld &w,glm::ivec3 c,bool geometry){UChunk chunk(c);if(geometry)chunk.SetBlockLocal({1,1,1},8);Require(w.GetChunkStorage().SaveChunk(c,chunk,w.GetWorldFolderPath(),*w.BlockRegistry),"save owned actual synchronous input");};
    for(int format=0;format<2;++format)
    {
      UWorld w(nullptr,nullptr);prepare(w,format?"json":"binary");w.GetChunkStorage().SetWriteFormat(format?ChunkWriteFormat::Json:ChunkWriteFormat::Binary);save(w,coord,true);
      auto &m=w.BlockWorld.GetChunkManager();const auto initial=m.ReadTerrainCreationSource();size_t witnesses=0,queries=0;bool okay=true;
      m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=Probe::Witness(m,Kind::Io,queries);});const auto loaded=Probe::LoadStored(w,coord);m.SetBeforeChunkAllocationFn({});
      Require(loaded==TerrainColumnRead::Loaded&&witnesses==1&&queries==8&&okay&&w.BlockWorld.GetBlock(cell)==8&&m.HasDecodedTerrainSlice(coord)&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete()&&!m.IsTerrainCreationSourceCurrent(initial),"actual stored binary/JSON source before geometry allocation");
      pass(format?"S02":"S01",{{"actual_cell",8},{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"ordinary_query_allocations",0},{"decoded",true},{"scope_retired",true}});
    }
    for(int mode=0;mode<2;++mode)
    {
      UWorld w(nullptr,nullptr);prepare(w,mode?"absent":"decoded-air");save(w,mode?coord+glm::ivec3(0,1,0):coord,mode!=0);auto &m=w.BlockWorld.GetChunkManager();
      using Boundary=TerrainSyncAirAllocationBoundary;Boundary::Manager=&m;Boundary::Coord=coord;Boundary::Seen=Boundary::Good=Boundary::Reading=false;Boundary::NestedRequests=0;
      struct Reset {~Reset(){observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;}} reset;
      observation::BeforeAttempt=&Boundary::Observe;const auto loaded=Probe::LoadStored(w,coord);observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;
      Require(Boundary::Seen&&Boundary::Good&&Boundary::NestedRequests==0&&m.HasLoadedAirSlice(coord)&&m.GetResidentTerrainColumnCount()==1&&m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual Io declaration before AIR allocation and retired scope");
      Require(mode?!m.HasDecodedTerrainSlice(coord)&&loaded==TerrainColumnRead::Deferred:m.HasDecodedTerrainSlice(coord)&&loaded==TerrainColumnRead::Loaded,"known absence is not full decoded/profile completion");
      pass(mode?"S04":"S03",{{"actual_AIR_preallocation_witness",true},{"read_allocation_requests",Boundary::NestedRequests},{"explicit_decoded",m.HasDecodedTerrainSlice(coord)},{"whole_column_loaded",loaded==TerrainColumnRead::Loaded},{"scope_retired",true}});
    }
    {
      UWorld w(nullptr,nullptr);prepare(w,"refusal");const auto old=coord+glm::ivec3(-2,0,0);save(w,old,true);save(w,coord,true);Require(Probe::LoadStored(w,old)==TerrainColumnRead::Loaded,"real old loaded column before refusal");
      auto &m=w.BlockWorld.GetChunkManager();size_t queries=0;bool okay=false,refused=false;
      m.SetBeforeChunkAllocationFn([&]{okay=Probe::Witness(m,Kind::Io,queries);throw std::bad_alloc{};});try{(void)Probe::LoadStored(w,coord);}catch(const std::bad_alloc &){refused=true;}m.SetBeforeChunkAllocationFn({});
      Require(refused&&okay&&queries==8&&!m.HasLoadedTerrainSlice(coord)&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete()&&w.BlockWorld.GetBlock(old*CHUNK_SIZE+glm::ivec3(1))==8,"actual sync refusal retires context and preserves old input/data");
      Require(Probe::LoadStored(w,coord)==TerrainColumnRead::Loaded&&w.BlockWorld.GetBlock(cell)==8,"same persisted input retries normally");pass("S05",{{"actual_refusal_retry",true},{"old_data_retained",true},{"scope_retired",true}});
    }
    {
      UWorld b(nullptr,nullptr),a(nullptr,nullptr);prepare(b,"foreign-b");prepare(a,"foreign-a");save(b,coord,true);auto &m=b.BlockWorld.GetChunkManager();bool unknown=false;
      m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});
      const auto loaded=Probe::LoadStoredForeign(a,b,coord);m.SetBeforeChunkAllocationFn({});
      Require(loaded==TerrainColumnRead::Loaded&&unknown&&b.BlockWorld.GetBlock(cell)==8&&!m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"foreign synchronous consumer keeps data without borrowing other world producer");
      pass("S06",{{"actual_foreign_consumer_rejected",true},{"actual_data_retained",true},{"scope_retired",true}});
    }
    {
      UWorld w(nullptr,nullptr);prepare(w,"direct");save(w,coord,true);auto &m=w.BlockWorld.GetChunkManager();
      const int loaded=w.GetChunkStorage().LoadTerrainColumn(coord,w.BlockWorld,w.GetWorldFolderPath(),*w.BlockRegistry,15,0);
      Require(loaded>0&&w.BlockWorld.GetBlock(cell)==8&&m.HasDecodedTerrainSlice(coord)&&m.ReadTerrainCreationSource().Complete()&&!m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().unscoped_cold_creation,"direct storage data preserved without closed future producer qualification");
      pass("S07",{{"actual_direct_data_retained",true},{"legacy_installed_source_complete",true},{"future_context_unqualified",true}});
    }
    {
      UWorld w(nullptr,nullptr);prepare(w,"missing");auto &m=w.BlockWorld.GetChunkManager();const auto loaded=Probe::LoadStored(w,coord);const auto s=m.ReadTerrainCreationSource();
      Require(loaded==TerrainColumnRead::Absent&&!m.HasLoadedTerrainSlice(coord)&&s.ColumnsUpper()==0&&s.ProducerContextComplete()&&s.producer_kind==Kind::None,"actual file miss installs no terrain and retires context");
      const auto layout=ReadCreatorIoInstallLayout();Require(layout["base"]["manager_bytes"]==(1064+64)&&layout["base"]["world_bytes"]==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&layout["base"]["record_payload_bytes"]==240,"priced fixed-owner prewrite bound;record layout unchanged");
      pass("S08",{{"actual_file_miss",true},{"layout",layout},{"read_source_value_bytes",sizeof(TerrainReadAdmissionSource)},{"ingress_source_value_bytes",sizeof(TerrainIngressSource)},{"scope_value_bytes",sizeof(TerrainCreationProducerScope)},{"new_persistent_owner_fields",0}});
    }
    out["status"]="PASS_C05_I03_ACTUAL_SYNCHRONOUS_IO_CONTEXTS_ONLY";
  }
  catch(const std::exception &error){observation::BeforeAttempt=nullptr;TerrainSyncAirAllocationBoundary::Manager=nullptr;out["exception"]=error.what();}
  return out;
}
inline nlohmann::json RunTerrainCreatorIoInstallPrefixes(const std::filesystem::path &report)
{
  using Json=nlohmann::json;
  Json out={{"status","FAIL"},{"families",Json::array()},{"I02_complete",false},{"C05_complete",false}};
  const auto require=[](bool v,const char *why){if(!v)throw std::runtime_error(why);};
  try
  {
    UBlockRegistry registry(nullptr);UBinaryChunkSerializer binary;UJsonChunkSerializer json;
    const glm::ivec3 coord(-7,-4,5),ground(-7,0,5),cell=coord*CHUNK_SIZE+glm::ivec3(1);
    UChunk solid(coord),empty(coord);solid.SetBlockLocal({1,1,1},8);solid.SetBlockLocal({2,1,1},8);
    const auto geometry=binary.Deserialize(binary.Serialize(coord,solid).bytes,coord,registry);
    const auto legacy=json.Deserialize(json.Serialize(coord,solid).bytes,coord,registry);
    const auto air=binary.Deserialize(binary.Serialize(coord,empty).bytes,coord,registry);
    UChunkStorageService storage;const auto root=std::filesystem::path(report.string()+".data");require(std::filesystem::create_directories(root),"fresh owned absent AIR fixture");
    const glm::ivec3 top(ground.x,-3,ground.z);UChunk saved(top);saved.SetBlockLocal({1,1,1},8);
    require(storage.SaveChunk(top,saved,root.string(),registry),"actual saved higher slice for known absence");
    const auto absent=storage.ReadKnownAbsentTerrainSlice(root.string(),coord);require(bool(absent),"actual current indexed absence");
    const std::array<const UChunkBuffer *,4> inputs{&geometry,&legacy,&air,nullptr};
    size_t total=0,gaps=0;
    for(size_t family=0;family<inputs.size();++family)
    {
      const auto run=[&](size_t prefix,bool observe)
      {
        Json result;UBlockWorld w;auto &m=w.GetChunkManager();TerrainSliceLoadOwnership ownership;
        bool accepted=false,refused=false;size_t attempts=0;
        const auto apply=[&]{return ApplyTerrainSliceLoad(w,coord,inputs[family],family==3?&*absent:nullptr,{ground,4},4,false,&ownership);};
        if(observe){observation::Scope scope(prefix);try{accepted=apply();}catch(const std::bad_alloc &){refused=true;}attempts=observation::Snapshot().attempts;}
        else accepted=apply();
        const bool present=m.HasChunk(coord)||m.HasLoadedAirSlice(coord);
        const bool complete=family==3?m.HasLoadedAirSlice(coord):m.HasDecodedTerrainSlice(coord);
        const bool count_ok=m.GetResidentTerrainColumnCount()==size_t(present);
        const bool receipt_ok=!m.HasLoadedAirSlice(coord)||ownership.GetAirInstallCount()==1;
        const bool atomic=!refused||!present||(complete&&receipt_ok&&count_ok);
        const bool retry=apply();
        const bool recovered=retry&&(family<2?w.GetBlock(cell)==8&&m.HasDecodedTerrainSlice(coord):m.HasLoadedAirSlice(coord))&&m.GetResidentTerrainColumnCount()==1;
        bool cancellation_ok=true,edit_ok=true;
        if(family>=2){const auto retired=ownership.RetireAir(m);cancellation_ok=retired.size()==1&&!m.HasLoadedAirSlice(coord)&&!m.GetResidentTerrainColumnCount();}
        if(family<2&&recovered){w.SetBlock(cell,7);edit_ok=apply()&&w.GetBlock(cell)==7;}
        result={{"prefix",prefix==SIZE_MAX?Json(nullptr):Json(prefix)},{"attempts",attempts},{"refused",refused},{"first_accepted",accepted},{"installed_after_refusal",present},
          {"complete_after_refusal",complete},{"resident_counter_consistent",count_ok},{"air_receipt_consistent",receipt_ok},{"atomic_or_complete",atomic},{"retry_completed",recovered},{"cancellation_exact",cancellation_ok},{"newer_edit_preserved",edit_ok},
          {"passed",count_ok&&receipt_ok&&atomic&&recovered&&cancellation_ok&&edit_ok}};
        return result;
      };
      (void)run(SIZE_MAX,false); // Real warm install and retirement before observing this family.
      const auto measured=run(SIZE_MAX,true);const size_t count=measured["attempts"].get<size_t>();
      require(measured["first_accepted"].get<bool>()&&count>0&&count<=256,"finite successful actual allocation baseline");
      Json rows=Json::array();size_t failed=0;
      for(size_t prefix=0;prefix<count;++prefix){auto row=run(prefix,true);if(!row["passed"].get<bool>())++failed;rows.push_back(std::move(row));}
      out["families"].push_back({{"family",family},{"successful_allocation_count",count},{"failed_prefixes",failed},{"rows",rows}});total+=count;gaps+=failed;
    }
    {
      UBlockWorld w;auto &m=w.GetChunkManager();TerrainSliceLoadOwnership ownership;
      require(ApplyTerrainSliceLoad(w,coord,nullptr,&*absent,{ground,4},4,false,&ownership)&&!m.HasDecodedTerrainSlice(coord),"actual known absence has no explicit decode authority");
      bool refused=false,pending_unknown=false;
      m.SetBeforeChunkAllocationFn([&]{pending_unknown=!m.HasDecodedTerrainSlice(coord);throw std::bad_alloc{};});
      try{geometry.ApplyToChunk(w,coord);}catch(const std::bad_alloc &){refused=true;}
      m.SetBeforeChunkAllocationFn({});
      require(refused&&pending_unknown&&!m.HasDecodedTerrainSlice(coord)&&m.HasLoadedAirSlice(coord)&&m.GetResidentTerrainColumnCount()==1&&ownership.GetAirInstallCount()==1,"prepared metadata cannot mint decoded AIR or change actual old absent owner on refusal");
      geometry.ApplyToChunk(w,coord);require(m.HasDecodedTerrainSlice(coord)&&w.GetBlock(cell)==8&&m.GetResidentTerrainColumnCount()==1,"same explicit input materializes complete geometry after real retry");
      w.SetBlock(cell,7);require(ApplyTerrainSliceLoad(w,coord,&geometry,nullptr,{ground,4},4,false)&&w.GetBlock(cell)==7,"materialized edit survives original immutable frame");
      require(ownership.RetireAir(m).empty()&&w.GetBlock(cell)==7,"old AIR receipt cannot retire actual materialized edit");
      out["pending_decoded_metadata_control"]={{"actual_absent_owner_preserved",true},{"prepared_metadata_unqualified",true},{"real_retry_decoded",true},{"materialized_edit_preserved",true}};
    }
    out["layout"]=TerrainIoInstallSourceProbe::ReadCreatorIoInstallLayout();
    out.update({{"status",gaps?"OBSERVED_IO_INSTALL_PREFIX_GAPS":"PASS_IO_INSTALL_PREFIX_SUBGATE_ONLY"},{"prefixes",total},{"failed_prefixes",gaps}});
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline nlohmann::json TerrainIoInstallSourceProbe::ReadCreatorIoInstallLayout()
{
  return {{"base",ReadTerrainCreatorSourceLayout()},{"air_ownership_bytes",sizeof(TerrainSliceLoadOwnership)},
    {"field_node_handle_bytes",sizeof(decltype(UChunkManager::LightFields)::node_type)},
    {"air_node_handle_bytes",sizeof(decltype(UChunkManager::LoadedAirSlices)::node_type)},
    {"chunk_node_handle_bytes",sizeof(decltype(UChunkManager::Chunks)::node_type)},
    {"decoded_node_handle_bytes",sizeof(decltype(UChunkManager::DecodedTerrainSlices)::node_type)},
    {"counter_node_handle_bytes",sizeof(decltype(UChunkManager::ResidentColumnTerrainCounts)::node_type)},
    {"new_persistent_owner_fields",0},{"new_queues",0}};
}
struct TerrainIoPostInstallAllocationBoundary
{
  inline static thread_local UChunkManager *Manager{};
  inline static thread_local glm::ivec3 Coord{};
  inline static thread_local bool Air{},Fired{};
  static void Observe(size_t) noexcept
  {
    if(Manager&&!Fired&&(Air?Manager->HasLoadedAirSlice(Coord):Manager->HasDecodedTerrainSlice(Coord)))
    {Fired=true;observation::State.fail_after=observation::State.attempts;}
  }
};
inline nlohmann::json TerrainIoInstallSourceProbe::RunCreatorIoPostInstall(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C05_complete",false}};
  try
  {
    for(int family=0;family<3;++family)
    {
      UWorld w(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(w,std::filesystem::path(report.string()+".data")/std::to_string(family));
      auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto &m=w.BlockWorld.GetChunkManager();const glm::ivec3 ground(-23,0,31),coord(-23,-4,31),cell=coord*CHUNK_SIZE+glm::ivec3(1);
      const auto saved_coord=family==2?glm::ivec3(ground.x,-3,ground.z):coord;UChunk chunk(saved_coord);if(family!=1)chunk.SetBlockLocal({1,1,1},8);
      Require(p.ChunkStorage->SaveChunk(saved_coord,chunk,p.WorldFolderPath,*w.BlockRegistry),"actual postinstall saved column input");
      Require(p.RequestAsyncTerrainColumnLoad(w,ground,4242)==TerrainColumnRead::Pending,"actual single-slice postinstall demand");Wait(w);
      Require(io.GetOutstandingLoadCount()==1&&io.CompletedLoads.Size()==1,"actual postinstall result ready");
      const void *credit=nullptr,*buffer=nullptr,*cancel=nullptr;std::weak_ptr<AsyncIoCredit> original_credit;
      io.CompletedLoads.InspectValues([&](const auto &v){credit=v.readCredit.get();buffer=v.decodedBuffer.get();cancel=v.cancellation.get();original_credit=v.readCredit;});
      using Boundary=TerrainIoPostInstallAllocationBoundary;Boundary::Manager=&m;Boundary::Coord=coord;Boundary::Air=family!=0;Boundary::Fired=false;
      bool refused=false;
      {
        observation::Scope observing;observation::BeforeAttempt=&Boundary::Observe;
        struct ResetObserver {~ResetObserver(){observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;}} reset;
        try{p.TickAsyncChunkIo(w,1,1000.0);}catch(const std::bad_alloc &){refused=true;}
        observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;
      }
      bool same=true;io.CompletedLoads.InspectValues([&](const auto &v){same&=credit==v.readCredit.get()&&buffer==v.decodedBuffer.get()&&cancel==v.cancellation.get();});
      Require(refused&&Boundary::Fired&&same&&io.GetOutstandingLoadCount()==1&&io.CompletedLoads.Size()==1&&p.PendingAsyncColumnLoadSlices.at(ground).consumed_slices.empty(),"postinstall failure preserves exact unacknowledged result");
      const size_t receipts=p.PendingAsyncColumnLoadSlices.at(ground).installed_terrain.GetAirInstallCount();
      Require(family==0?receipts==0:receipts==1,"installed AIR has actual exact cancellation ownership before failure");
      w.BlockWorld.SetBlock(cell,7);p.TickAsyncChunkIo(w,1,1000.0);
      const auto physical=io.GetOutstandingLoadCount();const bool pending=p.IsTerrainColumnDiskLoadPending(ground);
      out["retry_diagnostics"]={{"family",family},{"cell_after_retry",w.BlockWorld.GetBlock(cell)},{"original_credit_retired",original_credit.expired()},{"physical_after_retry",physical},{"pending_completion",pending},{"decoded_authority",m.HasDecodedTerrainSlice(coord)}};
      Require(w.BlockWorld.GetBlock(cell)==7&&original_credit.expired(),"postinstall retry cannot replay disk input over newer edit or retain consumed original credit");
      if(family==2)Require(!m.HasDecodedTerrainSlice(coord)&&pending,"known absence edit keeps real incomplete-column completion work without minting decoded authority");
      else Require(physical==0,"complete decoded input retires all original read work");
      out["cases"].push_back({{"family",family},{"actual_postinstall_refusal",true},{"same_result_retained",true},{"air_receipts_before_retry",receipts},{"newer_edit_preserved",true},{"original_credit_retired",true},{"physical_after_retry",physical},{"pending_completion",pending},{"decoded_authority",m.HasDecodedTerrainSlice(coord)}});
    }
    out["status"]="PASS_IO_POSTINSTALL_RETRY_EDIT_CONSERVATION_ONLY";
  }
  catch(const std::exception &error){observation::BeforeAttempt=nullptr;TerrainIoPostInstallAllocationBoundary::Manager=nullptr;out["exception"]=error.what();}
  return out;
}
inline nlohmann::json TerrainIoInstallSourceProbe::RunCreatorIoRefusal(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"C05_complete",false},{"K02_complete",false}};
  try
  {
    UWorld w(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(w,std::filesystem::path(report.string()+".data"));
    auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto &m=w.BlockWorld.GetChunkManager();
    const glm::ivec3 a(-23,0,31),b(-24,0,32);
    for(const auto c:{a,b})
    {
      const glm::ivec3 slice(c.x,-4,c.z);UChunk chunk(slice);chunk.SetBlockLocal({1,1,1},8);
      Require(p.ChunkStorage->SaveChunk(slice,chunk,p.WorldFolderPath,*w.BlockRegistry),"save actual owned one-slice inputs");
      Require(p.RequestAsyncTerrainColumnLoad(w,c,4242+uint64_t(c==b))==TerrainColumnRead::Pending,"two real one-slice IO demands admitted");
    }
    Wait(w);const auto physical_before=io.GetOutstandingLoadCount(),ready_before=io.CompletedLoads.Size();
    Require(physical_before==2&&ready_before==2&&p.PendingAsyncColumnLoadSlices.size()==2,"two actual ready physical IO outputs");
    std::array<const void *,2> credits{},buffers{},cancellations{};
    const auto identities=[&](bool save){size_t i=0;bool same=true;io.CompletedLoads.InspectValues([&](const auto &v){
      const size_t n=size_t(v.coord.x==b.x);if(save){credits[n]=v.readCredit.get();buffers[n]=v.decodedBuffer.get();cancellations[n]=v.cancellation.get();}
      else same&=credits[n]==v.readCredit.get()&&buffers[n]==v.decodedBuffer.get()&&cancellations[n]==v.cancellation.get();++i;});return i==2&&same;};
    Require(identities(true),"borrow identities of two real returned inputs without retaining owners");
    size_t calls=0;std::optional<observation::Scope> recovery;
    m.SetBeforeChunkAllocationFn([&]{++calls;recovery.emplace(0);throw std::bad_alloc{};});
    bool refused=false;try{p.TickAsyncChunkIo(w,2,1000.0);}catch(const std::bad_alloc &){refused=true;}
    const auto requests=observation::Snapshot().attempts;recovery.reset();
    m.SetBeforeChunkAllocationFn({});size_t consumed=0,remaining=0;
    for(const auto &row:p.PendingAsyncColumnLoadSlices){consumed+=row.second.consumed_slices.size();remaining+=row.second.remaining_results;}
    const auto physical_after=io.GetOutstandingLoadCount(),ready_after=io.CompletedLoads.Size();
    const bool preserved=refused&&physical_after==2&&ready_after==2&&consumed==0&&remaining==2&&identities(false);
    out.update({{"actual_geometry_allocation_refusal",refused},{"allocation_hook_calls",calls},{"physical_before",physical_before},{"ready_before",ready_before},
      {"physical_after",physical_after},{"ready_after",ready_after},{"consumed_slices_after",consumed},{"remaining_results_after",remaining},
      {"terrain_columns_after",m.GetResidentTerrainColumnCount()},{"same_results_preserved",preserved},{"ordinary_recovery_allocations",requests}});
    Require(refused&&calls==1&&requests==0&&!m.GetResidentTerrainColumnCount(),"actual first geometry allocation refused before install and recovery allocates0");
    if(preserved)
    {
      p.TickAsyncChunkIo(w,2,1000.0);
      const bool data=w.BlockWorld.GetBlock(a*CHUNK_SIZE+glm::ivec3(1,-63,1))==8&&w.BlockWorld.GetBlock(b*CHUNK_SIZE+glm::ivec3(1,-63,1))==8;
      Require(data&&io.GetOutstandingLoadCount()==0&&p.PendingAsyncColumnLoadSlices.empty(),"same two results retry and finalize without a new read");
      out["actual_same_results_retry"]=true;out["physical_after_retry"]=io.GetOutstandingLoadCount();
    }
    out["status"]=preserved?"PASS_IO_RESULT_RECOVERY_ONLY_CONTEXT_OPEN":"OBSERVED_IO_RESULT_OR_EARLY_ACK_LOSS";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
