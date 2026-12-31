#pragma once
#include "Test/TerrainCreatorIoContextFixture.h"
#include "Test/MemberCallbackStorageFixture.h"
namespace cutum
{
struct CooperativeDiskAirBoundary
{
  inline static thread_local UChunkManager *Manager{};
  inline static thread_local glm::ivec3 Coord{};
  inline static thread_local bool Seen{},Good{},Reading{};
  inline static thread_local size_t NestedRequests{};
  static void Observe(size_t) noexcept
  {
    if(Reading){++NestedRequests;return;}if(!Manager||Seen)return;
    Reading=true;const auto s=Manager->ReadTerrainCreationSource();
    if(s.declarations[1]&&!Manager->HasLoadedAirSlice(Coord)){Seen=true;Good=s.producer_kind==TerrainCreationProducerKind::Cooperative&&s.ProducerContextComplete()&&Manager->IsTerrainCreationSourceCurrent(s);}Reading=false;
  }
};
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunCreatorDiskContexts(const std::filesystem::path &report)
{
  TerrainPublicEditContext context;context.Init();
  Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual cooperative disk content");
  using Kind=TerrainCreationProducerKind;using Boundary=CooperativeDiskAirBoundary;
  Json out={{"status","FAIL"},{"cases",Json::array()},{"J04_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  const auto root=std::filesystem::path(report.string()+".data");const glm::ivec3 ground(-7,0,5),cell=ground*CHUNK_SIZE+glm::ivec3(1);
  const auto prepare=[&](UWorld &w,const std::string &label){CooperativeTerrainHandoffSourceProbe::Configure(w,root/label);w.Streaming->GetStreamer()->SetRequiredDataDomain(ground,0,true);};
  const auto save=[&](UWorld &w,glm::ivec3 coord,bool geometry){UChunk chunk(coord);if(geometry)chunk.SetBlockLocal({1,1,1},8);Require(w.GetChunkStorage().SaveChunk(coord,chunk,w.GetWorldFolderPath(),*w.BlockRegistry),"save owned actual cooperative disk frame");};
  const auto scan=[&](Session &op,UWorld &w){op.BeginLoad(w,w.GetWorldFolderPath());op.ChunkScanCursor=std::filesystem::directory_iterator(std::filesystem::path(w.GetWorldFolderPath())/"chunks");Require(op.ScanChunkFilesBatch(1000),"complete actual retained legacy input scan");};
  Json legacy=Json::array();
  for(int format=0;format<2;++format)for(int air=0;air<2;++air)
  {
    UWorld w(nullptr,nullptr);prepare(w,"legacy-"+std::to_string(format)+"-"+std::to_string(air));w.GetChunkStorage().SetWriteFormat(format?ChunkWriteFormat::Json:ChunkWriteFormat::Binary);save(w,ground,!air);Session op;scan(op,w);auto &m=w.BlockWorld.GetChunkManager();size_t witnesses=0,queries=0;bool okay=true;
    m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);});
    Boundary::Manager=&m;Boundary::Coord=ground;Boundary::Seen=Boundary::Good=Boundary::Reading=false;Boundary::NestedRequests=0;observation::BeforeAttempt=&Boundary::Observe;
    struct Reset {~Reset(){observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;}} reset;
    UNullProgressSink sink;op.HandlePhaseLoadChunks(w,sink,1);observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;m.SetBeforeChunkAllocationFn({});
    Require(op.ChunkFilesRead==1&&m.HasDecodedTerrainSlice(ground)&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete(),"actual legacy geometry/AIR scope retired with valid decoded provenance");
    Require(air?Boundary::Seen&&Boundary::Good&&!Boundary::NestedRequests:okay&&witnesses==1&&queries==8&&w.BlockWorld.GetBlock(cell)==8,"actual legacy preallocation known source");
    legacy.push_back({{"format",format},{"decoded_AIR",bool(air)},{"known_before_creation",true},{"passive_queries",queries},{"ordinary_query_allocations",0},{"AIR_nested_requests",Boundary::NestedRequests}});op.Cancel();
  }
  pass("L01",legacy);
  const auto spatial=[&](Session &op,UWorld &w){Require(w.GetChunkStorage().WriteStorageMarker(w.GetWorldFolderPath()),"write actual spatial storage marker");w.HasPersistedSave=UWorld::HasPersistedTerrainOnDisk(w.GetWorldFolderPath());Require(w.HasPersistedSave,"actual owned persisted terrain detected");op.BeginLoad(w,w.GetWorldFolderPath());op.Spatial.SpatialStreamingLoad=true;op.Spatial.SpatialCenter=ground;op.Spatial.SpatialRadius=0;Require(op.ScanChunkFilesBatch(0),"actual spatial branch seals empty legacy input");UNullProgressSink sink;op.HandlePhaseLoadChunks(w,sink,0);Require(op.Input.SpatialPlan&&op.Spatial.SpatialColumnQueue.size()==1,"actual sealed one-column spatial input");};
  Json columns=Json::array();
  for(int absent=0;absent<2;++absent)
  {
    UWorld w(nullptr,nullptr);prepare(w,"spatial-"+std::to_string(absent));auto settings=w.GetProceduralSettings();settings.MinHeight=-64;settings.MaxHeight=-1;w.SetProceduralSettings(settings);
    for(int y=absent?-1:-4;y<=-1;++y)save(w,{ground.x,y,ground.z},y==(absent?-1:-4));Session op;spatial(op,w);auto &m=w.BlockWorld.GetChunkManager();size_t queries=0;bool okay=true;m.SetBeforeChunkAllocationFn([&]{okay&=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);});
    Boundary::Manager=&m;Boundary::Coord={ground.x,absent?-4:-1,ground.z};Boundary::Seen=Boundary::Good=Boundary::Reading=false;Boundary::NestedRequests=0;observation::BeforeAttempt=&Boundary::Observe;struct Reset {~Reset(){observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;}} reset;
    UNullProgressSink sink;op.HandlePhaseSpatialChunks(w,sink,1);observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;m.SetBeforeChunkAllocationFn({});
    const glm::ivec3 air_coord(ground.x,absent?-4:-1,ground.z);Require(okay&&queries==8&&Boundary::Seen&&Boundary::Good&&!Boundary::NestedRequests&&m.HasLoadedAirSlice(air_coord)&&m.HasDecodedTerrainSlice(air_coord)==!absent&&op.Spatial.SpatialColumnsVisited==1,"actual signed spatial decoded/absent AIR source and unchanged decode authority");
    columns.push_back({{"known_absence",bool(absent)},{"passive_queries",queries},{"AIR_preallocation_witness",true},{"AIR_nested_requests",Boundary::NestedRequests},{"explicit_decoded",m.HasDecodedTerrainSlice(air_coord)}});op.Cancel();
  }
  pass("L03",columns);
  {
    UWorld w(nullptr,nullptr);prepare(w,"spatial-refusal");save(w,ground,true);Session op;spatial(op,w);auto &m=w.BlockWorld.GetChunkManager();size_t queries=0;bool known=false;std::optional<observation::Scope> recovery;
    m.SetBeforeChunkAllocationFn([&]{known=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);recovery.emplace(0);throw std::bad_alloc{};});UNullProgressSink sink;op.HandlePhaseSpatialChunks(w,sink,1);const auto requests=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
    Require(known&&requests==0&&op.Spatial.SpatialColumnQueueIndex==0&&op.Spatial.SpatialColumnsVisited==0&&!m.GetResidentTerrainColumnCount()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual spatial refusal retains exact row and returns without allocation");op.HandlePhaseSpatialChunks(w,sink,1);Require(w.BlockWorld.GetBlock(cell)==8&&op.Spatial.SpatialColumnsVisited==1,"same actual spatial row retries");op.Cancel();pass("L04",{{"known_before_refusal",known},{"ordinary_recovery_allocations",requests},{"same_spatial_row_retry",true},{"scope_retired",true}});
  }
  Json save_rows=Json::array();
  for(int refusal=0;refusal<2;++refusal)
  {
    UWorld w(nullptr,nullptr);prepare(w,"save-recovery-"+std::to_string(refusal));save(w,ground,true);const glm::ivec3 edit(2001,3,-2001);Require(w.AddObject("stone",BlockCenter(edit)),"actual admitted independent player edit");auto &m=w.BlockWorld.GetChunkManager();m.MarkTerrainColumnReadUnresolved(ground);Session op;op.BeginSave(w,w.GetWorldFolderPath());size_t queries=0;bool known=false;std::optional<observation::Scope> recovery;
    m.SetBeforeChunkAllocationFn([&]{known=TerrainCreatorGenerationContextProbe::Witness(m,Kind::Cooperative,queries);if(refusal){recovery.emplace(0);throw std::bad_alloc{};}});UNullProgressSink sink;const bool done=op.Tick(w,sink,1);const auto attempts=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
    Require(known&&!done&&!op.Failed&&w.BlockWorld.GetBlock(edit)==8,"actual Save Tick keeps recovery active silently and preserves player edit");
    if(refusal){Require(m.HasUnresolvedTerrainColumnRead(ground)&&w.BlockWorld.GetBlock(cell)==0,"actual refused Save recovery retains original unresolved intent");op.Tick(w,sink,1);}
    Require(!op.Failed&&!m.HasUnresolvedTerrainColumnRead(ground)&&w.BlockWorld.GetBlock(cell)==8&&w.BlockWorld.GetBlock(edit)==8&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual Save normal tick repairs same column automatically");
    const auto ingress=w.Streaming->GetStreamer()->GetTerrainIngressSource();Require(ingress.installed.Contains(ground.x,ground.z),"Save recovery published real one-column ingress before creation");save_rows.push_back({{"refusal",bool(refusal)},{"actual_Save_Tick",true},{"automatic_recovery",true},{"player_edit_preserved",true},{"actual_ingress_declared",true},{"refused_tick_allocation_attempts",attempts}});op.Cancel();
  }
  pass("L05",save_rows);
  Json controls=Json::array();
  for(int mode=0;mode<5;++mode)
  {
    UWorld w(nullptr,nullptr),other(nullptr,nullptr);prepare(w,"control-"+std::to_string(mode));save(w,ground,true);Session op;std::filesystem::path path=w.GetChunkStorage().ChunkFilePath(w.GetWorldFolderPath(),ground,ChunkDiskFormat::Binary);
    if(mode==0){save(w,ground+glm::ivec3(1,0,0),true);op.BeginLoad(w,w.GetWorldFolderPath());op.ChunkScanCursor=std::filesystem::directory_iterator(std::filesystem::path(w.GetWorldFolderPath())/"chunks");Require(!op.ScanChunkFilesBatch(0),"actual partial legacy scan remains unsealed");path=op.ChunkFiles.front();}
    else if(mode==1)op.BeginLoad(w,w.GetWorldFolderPath());
    else if(mode==2){Configure(other);op.BeginLoad(other,w.GetWorldFolderPath());op.ChunkScanCursor=std::filesystem::directory_iterator(std::filesystem::path(w.GetWorldFolderPath())/"chunks");Require(op.ScanChunkFilesBatch(1000),"actual foreign operation input scanned");}
    else if(mode==3){scan(op,w);const auto replacement=root/"replacement-folder";Require(std::filesystem::create_directories(replacement),"fresh actual replacement folder");w.SetWorldFolderPath(replacement.string());TerrainIoInstallSourceProbe::Wait(w);}
    else {auto &m=w.BlockWorld.GetChunkManager();m.MarkTerrainColumnReadUnresolved(ground);op.BeginSave(w,w.GetWorldFolderPath());CallbackRootSourceProbe::DropStreamer(w);}
    auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();});UNullProgressSink sink;
    if(mode==4)op.HandlePhaseInit(w,sink,1);else if(mode==0)op.HandlePhaseLoadChunks(w,sink,1);else Require(op.LoadOneChunkFile(w,path),"actual raw/foreign/folder control retains valid legacy data");m.SetBeforeChunkAllocationFn({});Require(unknown&&m.GetResidentTerrainColumnCount()==1,"unsupported actual control preserves data without qualification");controls.push_back({{"kind",mode},{"unsupported_before_creation",true},{"actual_data_retained",true}});op.Cancel();
  }
  {
    UWorld w(nullptr,nullptr);prepare(w,"invalid-profile");save(w,ground,true);Session op;spatial(op,w);w.ProceduralTemplate.MinHeight=16;w.ProceduralTemplate.MaxHeight=0;size_t requests=SIZE_MAX;bool rejected=true;{observation::Scope deny(0);for(int i=0;i<8;++i)rejected&=!op.IsCooperativeDiskInputCurrent(w,ground,w.GetWorldFolderPath(),op.Input.SpatialPlan,true);requests=observation::Snapshot().attempts;}Require(rejected&&requests==0,"actual invalid profile source cannot qualify and queries allocate0");op.Cancel();controls.push_back({{"kind",5},{"invalid_profile_rejected",true},{"ordinary_query_allocations",requests}});
  }
  pass("L06",controls);pass("L07",{{"input_source_bytes",sizeof(CooperativeTerrainInputSource)},{"read_source_bytes",sizeof(TerrainReadAdmissionSource)},{"ingress_source_bytes",sizeof(TerrainIngressSource)},{"scope_value_bytes",sizeof(TerrainCreationProducerScope)},{"session_bytes",sizeof(Session)},{"base",ReadTerrainCreatorSourceLayout()}});
  out["status"]="PASS_COOPERATIVE_DISK_CREATOR_CONTEXTS_REQUIRES_JOIN";return out;
}
}
