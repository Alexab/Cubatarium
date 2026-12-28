#pragma once
#include "Test/TerrainReadAdmissionSourceFixture.h"
#include "World/IO/JsonChunkSerializer.h"
#include "Core/Memory/RootStorageSource.h"
#include "World/Core/WorldOwnedStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogConstructionComposition.h"
#include <climits>

namespace cutum
{
struct TerrainIoInstallSourceProbe
{
  static nlohmann::json RunCreatorIoRefusal(const std::filesystem::path &report);
  static nlohmann::json RunCreatorIoPostInstall(const std::filesystem::path &report);
  static nlohmann::json ReadCreatorIoInstallLayout();
  static nlohmann::json RunCreatorIoSync(const std::filesystem::path &report);
  static nlohmann::json RunCreatorIoAsync(const std::filesystem::path &report);
  static nlohmann::json RunCreatorIoControls(const std::filesystem::path &report);
  using Json=nlohmann::json;
  using Clock=std::chrono::steady_clock;
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static void Registry(UWorld &world)
  {
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    world.BlockWorld.SetFluidDefinitions(defs.get());
  }
  static void Configure(UWorld &world,const std::filesystem::path &root,ChunkWriteFormat format=ChunkWriteFormat::Binary)
  {
    TerrainReadAdmissionSourceProbe::Configure(world,root);
    world.ProceduralTemplate.MaxHeight=-1;world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    world.Persistence->SetChunkWriteFormat(format);
  }
  static void Frames(UWorld &world,glm::ivec3 ground,int local_x=1,bool only_top=false)
  {
    auto &p=*world.Persistence;
    for(int cy=only_top?-1:-4;cy<=-1;++cy)
    {
      const glm::ivec3 coord(ground.x,cy,ground.z);UChunk chunk(coord);
      if(cy==(only_top?-1:-4))chunk.SetBlockLocal({local_x,1,1},8);
      Require(p.ChunkStorage->SaveChunk(coord,chunk,p.WorldFolderPath,*world.BlockRegistry),"save only newly generated real signed-height fixture frames");
    }
  }
  static UChunkBuffer Air(UWorld &world,glm::ivec3 coord)
  {
    UBinaryChunkSerializer codec;UChunk empty(coord);
    return codec.Deserialize(codec.Serialize(coord,empty).bytes,coord,*world.BlockRegistry);
  }
  static Json View(const UWorld &world)
  {
    auto &p=*world.Persistence;const auto s=p.ReadTerrainIoInstallSource(world);
    Require(s.Complete()&&p.IsTerrainIoInstallSourceCurrent(world,s),"actual IO install source current and complete");
    return {{"plans",s.reads.plans},{"cooldowns",s.reads.cooldowns},{"physical_reads",s.reads.io_enabled?s.reads.io.admitted[0]:0},
      {"ready_reads",s.reads.io_enabled?s.reads.io.completed[0]:0},{"decoded_columns",s.install.decoded_columns},{"absent_columns",s.install.absent_columns},
      {"partial_columns_upper",*s.PartialInstallColumnsUpper()},{"physical_columns_upper",*s.PhysicalReadColumnsUpper()},
      {"io_owner_columns_upper",*s.IoOwnerColumnsUpper()},{"resident_columns",s.resident.Get(TerrainResidencyCell::TerrainColumns)},
      {"resident_air",s.resident.Get(TerrainResidencyCell::LoadedAirSlices)},{"resident_geometry",s.resident.Get(TerrainResidencyCell::GeometryChunks)}};
  }
  static void Wait(UWorld &world)
  {Require(world.Persistence->AsyncChunkIo->WaitIdleFor(std::chrono::seconds(10)),"actual IO worker completion within finite deadline");}
  static void Park(UWorld &world,TerrainReadAdmissionSourceProbe::Gate &gate)
  {TerrainReadAdmissionSourceProbe::Park(*world.Persistence->AsyncChunkIo,gate);}
  static void ReleaseCancelled(UWorld &world)
  {
    Wait(world);auto &io=*world.Persistence->AsyncChunkIo;io.NoteLoadCancellation();io.DiscardCancelledLoads();
    Require(!io.GetOutstandingLoadCount(),"last cancelled physical read credit retired");
  }
  static std::vector<AsyncChunkLoadResult> Partial(UWorld &world,glm::ivec3 ground,int cy=-1)
  {
    auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
    Require(p.RequestAsyncTerrainColumnLoad(world,ground,4242)==TerrainColumnRead::Pending,"real four-slice disk demand admitted");Wait(world);
    auto escaped=io.DrainLoads();Require(escaped.size()==4,"real four-slice results returned without losing credits");
    const auto selected=std::find_if(escaped.begin(),escaped.end(),[&](const auto &r){return r.coord.y==cy;});
    Require(selected!=escaped.end(),"exact signed slice selected from actual results");io.RequeueLoads(&*selected,1);escaped.erase(selected);
    p.TickAsyncChunkIo(world,1,1000.0);
    Require(p.PendingAsyncColumnLoadSlices.size()==1&&world.BlockWorld.GetChunkManager().HasLoadedAirSlice({ground.x,cy,ground.z}),"actual Tick installs partial AIR while column plan remains pending");
    return escaped;
  }
  static Json FrameGuards(UWorld &world)
  {
    UBinaryChunkSerializer binary;UJsonChunkSerializer json;const glm::ivec3 coord(-7,-4,5),ground(-7,0,5);
    UChunk solid(coord);solid.SetBlockLocal({1,1,1},8);size_t decoded=0,legacy=0;
    for(const IUChunkSerializer *codec:std::array<const IUChunkSerializer*,2>{&binary,&json})
    {
      auto frame=codec->Deserialize(codec->Serialize(coord,solid).bytes,coord,*world.BlockRegistry);
      const auto source=frame.ReadDecodedTerrainWriteSource(coord);
      Require(source.Complete()&&frame.IsDecodedTerrainWriteSourceCurrent(source)&&source.domain.decoded_columns==1,"real binary/JSON validated source is one target column");
      auto wrong=source;wrong.buffer=&solid;Require(!frame.IsDecodedTerrainWriteSourceCurrent(wrong)&&!frame.ReadDecodedTerrainWriteSource({coord.x+1,coord.y,coord.z}).Complete(),"foreign decoded owner/target refuses");
      UBlockWorld empty;
      Require(!ApplyTerrainSliceLoad(empty,coord,&frame,nullptr,{ground,4},5,false)&&
        !ApplyTerrainSliceLoad(empty,coord,&frame,nullptr,{{ground.x+1,0,ground.z},4},4,false)&&
        !ApplyTerrainSliceLoad(empty,coord,&frame,nullptr,{ground,4},4,true)&&!empty.GetChunkManager().GetResidentTerrainColumnCount(),"stale foreign cancelled token installs no terrain");
      frame.SetLightPacked({(ground.x+1)*CHUNK_SIZE,coord.y*CHUNK_SIZE,ground.z*CHUNK_SIZE},1);
      Require(!frame.ReadDecodedTerrainWriteSource(coord).Complete()&&!frame.IsDecodedTerrainWriteSourceCurrent(source)&&
        !ApplyTerrainSliceLoad(empty,coord,&frame,nullptr,{ground,4},4,false),"post-decode foreign light write invalidates original exact-frame authority");
      const auto bytes=codec->Serialize(coord,solid).bytes;
      Require(!codec->Deserialize(bytes,{INT_MAX,0,0},*world.BlockRegistry).ReadDecodedTerrainWriteSource({INT_MAX,0,0}).Complete(),"codec refuses unaddressable slice before coordinate arithmetic");++decoded;
    }
    UChunk empty(coord);const auto encoded=binary.Serialize(coord,empty).bytes;
    for(int version=1;version<=3;++version)
    {
      auto bytes=encoded;bytes[4]=static_cast<uint8_t>(version);bytes.resize(29+(version>=2?4100:0)+(version>=3?4100:0));
      auto frame=binary.Deserialize(bytes,coord,*world.BlockRegistry);UBlockWorld target;
      Require(frame.ReadDecodedTerrainWriteSource(coord).Complete()&&ApplyTerrainSliceLoad(target,coord,&frame,nullptr,{ground,4},4,false)&&
        target.GetChunkManager().HasDecodedTerrainSlice(coord),"actual legacy CCHK1-3 installs validated AIR into exactly one column");++legacy;
    }
    const std::string text=R"({"voxels":[]})";auto frame=json.Deserialize({text.begin(),text.end()},coord,*world.BlockRegistry);UBlockWorld target;
    Require(frame.ReadDecodedTerrainWriteSource(coord).Complete()&&ApplyTerrainSliceLoad(target,coord,&frame,nullptr,{ground,4},4,false),"actual legacy sparse JSON installs validated AIR");++legacy;
    UChunkBuffer unknown;auto invalid=encoded;invalid.push_back(0);
    Require(!unknown.ReadDecodedTerrainWriteSource(coord).Complete()&&!binary.Deserialize(invalid,coord,*world.BlockRegistry).ReadDecodedTerrainWriteSource(coord).Complete(),"unknown and trailing invalid frame cannot supply write source");
    Require(TerrainSliceInstallDomain::Addressable({INT_MIN/CHUNK_SIZE,INT_MIN/CHUNK_SIZE,INT_MAX/CHUNK_SIZE},CHUNK_SIZE)&&
      !TerrainSliceInstallDomain::Addressable({INT_MAX,0,0},CHUNK_SIZE)&&
      !TerrainSliceInstallDomain::Columns(SIZE_MAX,2)&&!TerrainSliceInstallDomain::Columns(1,0),"checked exact coordinate and cardinality boundaries");
    return {{"formats",decoded},{"legacy_versions_and_json",legacy},{"mutated_foreign_unknown_and_token_controls",true},{"coordinate_overflow_rejected",true}};
  }
  static Json RunDefaultOwnerJoin(const std::filesystem::path &report)
  {
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(Clock::now().time_since_epoch().count()));
    auto owner=std::make_shared<UWorld>(nullptr,nullptr);auto &world=*owner;
    Configure(world,root);const glm::ivec3 read_ground(-7,0,5),save_ground(-6,0,5);Frames(world,read_ground);Frames(world,save_ground);
    UBinaryChunkSerializer codec;
    for(int cy=-4;cy<=-1;++cy)
    {
      const glm::ivec3 coord(save_ground.x,cy,save_ground.z);UChunk chunk(coord);if(cy==-4)chunk.SetBlockLocal({1,1,1},8);
      const auto frame=codec.Deserialize(codec.Serialize(coord,chunk).bytes,coord,*world.BlockRegistry);
      Require(ApplyTerrainSliceLoad(world.BlockWorld,coord,&frame,nullptr,{save_ground,4},4,false),"default world owns real complete resident save input");
    }
    auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
    Require(p.RequestAsyncTerrainColumnLoad(world,read_ground,6001)==TerrainColumnRead::Pending&&!p.TrySaveTerrainColumnForUnload(world,save_ground),"default persistence admits actual cold read and resident save");Wait(world);
    AllocatorSourcePhase phase(NewRootStorageEpoch(),0),root_phase(NewRootStorageEpoch(),1);
    const auto parent=CaptureSharedRootStorage(owner,root_phase,true);const auto world_source=world.InspectOwnedGeneratorsAndCallbacks(nullptr,nullptr,true);
    std::array<size_t,RootStorageClasses> expected{};expected[static_cast<size_t>(RootStorageClass::World)]=1;
    std::vector<const RootStorageSnapshot*> root_views{&parent};std::vector<const WorldOwnedStorageSnapshot*> world_views{&world_source};
    for(int i=0;i<64;++i){root_views.push_back(&parent);world_views.push_back(&world_source);}
    const auto roots_join=JoinRootStorage(root_phase,root_views,expected,true,true);
    const auto worlds_join=JoinWorldOwnedStorage(world_views,1,true,true);
    Require(parent.supported&&world_source.supported&&roots_join.supported&&roots_join.requested==parent.requested&&worlds_join.supported,"actual default root/world factories deduplicate64 aliases");
    auto reads=io.DrainLoads();auto saves=io.DrainSaves();Require(reads.size()==4&&saves.size()==5,"actual default owners return4 reads and5 full-profile save ACKs");
    const AsyncIoReturnedBatches returned{&reads,&saves,nullptr};
    const auto borrowed=io.InspectBorrowedIoRoots(phase,*p.ChunkStorage,*world.BlockRegistry);
    std::array<AsyncIoStorageIdentity,64> identities{},scratch{};
    const auto sample=[&](const AsyncIoReturnedBatches *cohorts,size_t count){
      const auto queues=io.InspectRetainedIo(identities.data(),identities.size(),&phase,cohorts,count);
      return JoinAsyncIoWorkers(phase,borrowed,queues,identities.data(),queues.shared_blocks,nullptr,0,scratch.data(),scratch.size());};
    const auto joined=sample(&returned,1);const auto domain=p.ReadTerrainIoInstallSource(world);
    const auto memory=p.InspectTerrainIoMemory(world.BlockWorld.GetChunkManager(),identities.data(),identities.size());
    Require(joined.supported&&joined.admitted_slots==std::array<size_t,4>{4,5,0,0}&&joined.returned_slots&&joined.returned_backing&&
      domain.Complete()&&p.IsTerrainIoRootBindingCurrent(world,domain,phase,borrowed)&&domain.reads.io.admitted==joined.admitted_slots&&
      domain.reads.plans==1&&domain.saves.batches==1&&domain.saves.markers==1&&domain.saves.receipts==1&&
      memory.pending_reads==1&&memory.pending_saves==1&&memory.save_receipts==1&&memory.resident_save_holds==1,
      "actual default IO byte join matches producer credits and separate resident save veto without count-derived cap");
    CatalogResourceRoots catalog_roots;catalog_roots.registry=world.BlockRegistry.get();
    const auto registry=MeasureCatalogStorage(nullptr,0,nullptr,0,{},catalog_roots);const auto catalog=BoundRetainedCatalogRequests(registry);
    NameStorageEnvelope combined{joined.requested,joined.supported&&catalog.supported,catalog.overflow};NameStorageAdd(combined,catalog.requested_heap_upper);
    Require(combined.supported&&!combined.overflow&&registry.Objects(CatalogObjectKind::Registry)==1&&
      borrowed.registry==reinterpret_cast<uintptr_t>(world.BlockRegistry.get()),"actual borrowed registry catalog graph is composed once");
    Require(!sample(nullptr,0).supported,"omitting actual delivered owners cannot qualify unmatched physical credits");
    const std::array repeated{returned,returned};Require(!sample(repeated.data(),repeated.size()).supported,"duplicate caller cohort cannot be counted twice");
    for(int field=0;field<5;++field)
    {
      auto wrong=borrowed;
      if(field==0)++wrong.storage;else if(field==1)++wrong.registry;else if(field==2)++wrong.registry_lifetime;else if(field==3)++wrong.io;else ++wrong.epoch;
      Require(!p.IsTerrainIoRootBindingCurrent(world,domain,phase,wrong),"foreign actual storage registry lifetime IO or phase cannot bind default world join");
    }
    UWorld foreign_world(nullptr,nullptr);Require(!p.IsTerrainIoRootBindingCurrent(foreign_world,domain,phase,borrowed),"foreign submitting world cannot bind default IO roots");
    const auto owner_count=owner.use_count(),clock_refs=domain.reads.world_identity.use_count();size_t attempts=SIZE_MAX;bool query_okay=true;
    {
      observation::Scope refuse(0);
      for(int i=0;i<8;++i)
      {
        const auto current=p.ReadTerrainIoInstallSource(world);const auto physical=sample(&returned,1);
        const auto parent_join=JoinRootStorage(root_phase,root_views,expected,true,true);
        const auto world_join=JoinWorldOwnedStorage(world_views,1,true,true);
        query_okay&=current.Complete()&&p.IsTerrainIoRootBindingCurrent(world,current,phase,borrowed)&&physical.supported&&
          physical.admitted_slots==joined.admitted_slots&&physical.requested==joined.requested&&
          parent_join.supported&&parent_join.requested==parent.requested&&world_join.supported&&world_join.requested==worlds_join.requested;
      }
      attempts=observation::Snapshot().attempts;
    }
    Require(query_okay&&!attempts&&owner.use_count()==owner_count&&domain.reads.world_identity.use_count()==clock_refs,"eight default IO/root/world queries allocate0 and preserve strong owners");
    Require(!p.TrySaveTerrainColumnForUnload(world,save_ground)&&p.ChunkStorage->IsColumnSavePending(save_ground),"returned ACKs still veto unload until actual consumer");
    p.CancelAsyncTerrainColumnLoad(world,read_ground);reads.clear();io.CompletedSaves.PushRange(saves.data(),saves.size());saves.clear();p.TickAsyncChunkIo(world,16,1000.0);
    Require(!p.PendingAsyncColumnLoadSlices.size()&&!p.PendingAsyncColumnSaveSlices.size()&&!io.GetOutstandingLoadCount()&&!io.GetOutstandingWriteCount()&&
      p.TrySaveTerrainColumnForUnload(world,save_ground)&&world.BlockWorld.GetBlock({save_ground.x*CHUNK_SIZE+1,-63,save_ground.z*CHUNK_SIZE+1})==8,
      "actual default cancel/ACK consumer releases metadata and credits while resident data stays authoritative");
    const auto final=View(world);const auto final_source=p.ReadTerrainIoInstallSource(world);phase.Close();
    Require(!sample(&returned,1).supported&&!p.IsTerrainIoRootBindingCurrent(world,final_source,phase,borrowed),"closed epoch cannot reuse old physical/world source");root_phase.Close();
    Require(!JoinRootStorage(root_phase,root_views,expected,true,true).supported,"closed ordinary root epoch rejected");
    return {{"schema","terrain-io-default-owner-join-n11.v1"},{"status","PASS_SCOPED_N11_III_DEFAULT_OWNER_IO_JOIN"},
      {"actual_admitted_slots",joined.admitted_slots},{"actual_returned",{reads.capacity(),saves.capacity()}},{"io_requested",joined.requested},
      {"registry_upper",catalog.requested_heap_upper},{"io_and_registry_upper",combined.requested},{"default_root_requested",parent.requested},
      {"default_world_component_requested",worlds_join.requested},{"aliases",64},{"missing_duplicate_foreign_closed_controls",true},
      {"resident_save_holds",memory.resident_save_holds},{"source_query_count",8},{"source_query_requests",attempts},{"strong_owner_counts_unchanged",true},
      {"exact_current_default_io_producers",true},{"actual_cancel_ack_retirement_and_ram",true},{"after_actual_consumers",final},
      {"idle_world_io_storage_registry_lifetime_binding",true},
      {"whole_default18_or_process_qualified",false},{"whole_N_qualified",false},{"N11_complete",false}};
  }
  static Json Run(const std::filesystem::path &report)
  {
    UWorld boundary_world(nullptr,nullptr);Registry(boundary_world);auto &bp=*boundary_world.Persistence;
    boundary_world.ProceduralTemplate.MinHeight=-64;boundary_world.ProceduralTemplate.MaxHeight=-1;
    boundary_world.BlockWorld.SetVerticalProfile(boundary_world.ProceduralTemplate.GetVerticalProfile());
    const glm::ivec3 bc(-7,-4,5);UChunk solid(bc);solid.SetBlockLocal({1,1,1},8);UBinaryChunkSerializer codec;
    auto buffer=codec.Deserialize(codec.Serialize(bc,solid).bytes,bc,*boundary_world.BlockRegistry);
    Require(ApplyTerrainSliceLoad(boundary_world.BlockWorld,bc,&buffer,nullptr,{{bc.x,0,bc.z},4},4,false),"real boundary geometry install before observational source check");
    const bool data=boundary_world.BlockWorld.GetBlock({bc.x*CHUNK_SIZE+1,-63,bc.z*CHUNK_SIZE+1})==8;
    const auto bs=bp.ReadTerrainIoInstallSource(boundary_world);
    const std::array<bool,3> boundary{data&&!bp.AsyncChunkIo,!bs.reads.plans&&!bs.saves.batches,
      bs.Complete()&&bp.IsTerrainIoInstallSourceCurrent(boundary_world,bs)&&buffer.ReadDecodedTerrainWriteSource(bc).Complete()};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","terrain-io-install-i06.v1"},{"status","FAIL"},
      {"boundary_checks",boundary},{"boundary_data_preserved",data},{"exception","actual validated decoded-slice install source boundary"},{"N11_complete",false}};
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(Clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(root),"fresh install-ownership fixture output");
    Json lifecycle=Json::array(),overlap=Json::array(),retry=Json::array(),frames,folder;size_t query_attempts=SIZE_MAX;
    for(int format=0;format<2;++format)
    {
      UWorld world(nullptr,nullptr);Configure(world,root/(format?"json":"binary"),format?ChunkWriteFormat::Json:ChunkWriteFormat::Binary);
      const glm::ivec3 ground(-7,0,5);Frames(world,ground);auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
      auto escaped=Partial(world,ground);const auto partial=View(world);Require(partial["physical_reads"]==3&&partial["resident_air"]==1,"partial AIR overlaps resident owner while3 actual returned results remain physical");
      if(!format)
      {
        frames=FrameGuards(world);TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
        const auto base=p.ReadTerrainIoInstallSource(world);const auto world_refs=base.reads.world_identity.use_count(),credit_refs=base.reads.io.owners[0].use_count();bool okay=true;
        {
          std::array<TerrainIoInstallSource,8> sources;observation::Scope refuse(0);
          for(auto &s:sources){s=p.ReadTerrainIoInstallSource(world);okay&=s.Complete()&&p.IsTerrainIoInstallSourceCurrent(world,s);}query_attempts=observation::Snapshot().attempts;
        }
        Require(okay&&!query_attempts&&base.reads.world_identity.use_count()==world_refs&&base.reads.io.owners[0].use_count()==credit_refs,"eight IO install queries allocate0 and add no strong owners");
        auto missing=base;missing.install.covered&=~1u;auto zero=base;zero.install.decoded_columns=0;
        auto overflow=base;overflow.reads.owner_limit=SIZE_MAX-UAsyncChunkIO::kMaxOutstandingLoads;
        auto foreign=base;foreign.resident.owner=&base;
        Require(!missing.Complete()&&!zero.Complete()&&!overflow.IoOwnerColumnsUpper()&&!p.IsTerrainIoInstallSourceCurrent(world,foreign),"missing zero checked-union overflow and foreign resident source reject");
      }
      auto last=escaped.front().readCredit;p.CancelAsyncTerrainColumnLoad(world,ground);const auto cancelled=View(world);
      Require(cancelled["plans"]==0&&cancelled["physical_reads"]==3&&cancelled["resident_columns"]==0,"cancelled plan retires exact AIR but does not hide escaped physical owners");
      escaped.clear();const auto alias=View(world);Require(alias["physical_reads"]==1,"last alias still owns one actual credit");last.reset();const auto retired=View(world);
      Require(retired["physical_reads"]==0,"last physical read owner retires independently of plan");
      Require(p.RequestAsyncTerrainColumnLoad(world,ground,4343)==TerrainColumnRead::Pending,"same real column readmitted after cancellation");Wait(world);p.TickAsyncChunkIo(world,16,1000.0);
      const auto complete=View(world);Require(complete["plans"]==0&&complete["physical_reads"]==0&&complete["resident_columns"]==1&&complete["resident_air"]==3&&complete["resident_geometry"]==1,"actual full binary/JSON signed profile installs one resident column");
      lifecycle.push_back({{"format",format?"json":"binary"},{"partial",partial},{"cancelled",cancelled},{"last_alias",alias},{"last_release",retired},{"full",complete}});
    }
    for(int mode=0;mode<4;++mode)
    {
      UWorld world(nullptr,nullptr);Configure(world,root/("overlap-"+std::to_string(mode)));const glm::ivec3 ground(-6,0,4),coord(-6,-1,4);Frames(world,ground);
      auto &p=*world.Persistence;auto &manager=world.BlockWorld.GetChunkManager();
      if(mode==0){const auto air=Air(world,coord);Require(ApplyTerrainSliceLoad(world.BlockWorld,coord,&air,nullptr,{ground,4},4,false),"actual pre-existing decoded AIR");}
      auto escaped=Partial(world,ground);
      if(mode==1)world.BlockWorld.SetBlock({ground.x*CHUNK_SIZE+1,-15,ground.z*CHUNK_SIZE+1},8);
      if(mode==3)
      {
        const auto geometry=std::find_if(escaped.begin(),escaped.end(),[](const auto &r){return r.coord.y==-4;});Require(geometry!=escaped.end(),"actual geometry sibling exists");
        p.AsyncChunkIo->RequeueLoads(&*geometry,1);escaped.erase(geometry);p.TickAsyncChunkIo(world,1,1000.0);
      }
      const auto old=p.ReadTerrainIoInstallSource(world);p.CancelAsyncTerrainColumnLoad(world,ground,mode==2);escaped.clear();ReleaseCancelled(world);
      Require(manager.HasLoadedTerrainSlice(coord)&&manager.GetResidentTerrainColumnCount()==1,"pre-existing edited retained-for-save or geometry-overlap AIR remains authoritative");
      if(mode==1)Require(world.BlockWorld.GetBlock({ground.x*CHUNK_SIZE+1,-15,ground.z*CHUNK_SIZE+1})==8,"local edit survives exact AIR cancellation");
      if(mode==3)Require(manager.HasLoadedTerrainSlice({ground.x,-4,ground.z}),"geometry sibling survives partial cancellation");
      Require(!p.RequestAsyncTerrainColumnSave(world,ground),"partial profile cannot authorize full-column save");
      if(mode!=0)Require(!p.IsTerrainIoInstallSourceCurrent(world,old)||mode==2,"resident mutation invalidates previous install source");
      overlap.push_back({{"mode",mode},{"after_cancel",View(world)},{"partial_save_refused",true}});
    }
    for(int recover=0;recover<2;++recover)
    {
      UWorld world(nullptr,nullptr);Configure(world,root/(recover?"retry-recover":"retry-cancel"));const glm::ivec3 ground(-5,0,3);Frames(world,ground);
      auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;const auto path=p.ChunkStorage->ChunkFilePath(p.WorldFolderPath,{ground.x,-4,ground.z},ChunkDiskFormat::Binary);std::vector<uint8_t> original;
      Require(p.ChunkStorage->ReadBytesFromFile(path,original),"capture only generated failing frame");{std::ofstream out(path,std::ios::binary|std::ios::trunc);out.put('X');Require(bool(out),"owned invalid frame written");}
      Require(p.RequestAsyncTerrainColumnLoad(world,ground,4444)==TerrainColumnRead::Pending,"real retry case admitted");Wait(world);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      Require(p.ChunkStorage->WriteBytesAtomically(path,original),"repair only owned fixture frame before next workers run");
      const auto old_cancel=p.PendingAsyncColumnLoadSlices.at(ground).cancellation;p.TickAsyncChunkIo(world,16,1000.0);
      const auto &state=p.PendingAsyncColumnLoadSlices.at(ground);Require(state.retry_generation==1&&state.installed_terrain.GetAirInstallCount()==3&&old_cancel->load()&&state.cancellation!=old_cancel,"actual retry moves3 exact AIR receipts to new demand and cancellation owner");
      const auto transferred=View(world);
      if(recover){gate.release.store(true);Wait(world);p.TickAsyncChunkIo(world,16,1000.0);Require(p.PendingAsyncColumnLoadSlices.empty()&&world.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({ground.x,-4,ground.z}),"real repaired retry completes validated geometry without replaying resident AIR");}
      else {p.CancelAsyncTerrainColumnLoad(world,ground);Require(!world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"cancel after actual retry retires exactly transferred unchanged AIR");gate.release.store(true);ReleaseCancelled(world);}
      retry.push_back({{"recovered",bool(recover)},{"transferred",transferred},{"after",View(world)}});
    }
    {
      UWorld world(nullptr,nullptr);Configure(world,root/"folder-old");const glm::ivec3 ground(-4,0,2);Frames(world,ground);auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;
      auto escaped=Partial(world,ground);auto last=escaped.front().readCredit;const auto prior=p.ReadTerrainIoInstallSource(world);
      p.SetWorldFolderPath((root/"folder-new").string());Require(!p.IsTerrainIoInstallSourceCurrent(world,prior)&&!world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"folder switch retires only owned partial AIR and invalidates prior source");Frames(world,ground,2);Wait(world);
      Require(p.RequestAsyncTerrainColumnLoad(world,ground,4242)==TerrainColumnRead::Pending,"same coordinate/id new-folder demand admitted with new cancellation owner");Wait(world);
      io.RequeueLoads(std::move(escaped));escaped.clear();p.TickAsyncChunkIo(world,16,1000.0);
      const auto current=View(world);Require(current["plans"]==0&&current["physical_reads"]==1&&
        world.BlockWorld.GetBlock({ground.x*CHUNK_SIZE+1,-63,ground.z*CHUNK_SIZE+1})==0&&
        world.BlockWorld.GetBlock({ground.x*CHUNK_SIZE+2,-63,ground.z*CHUNK_SIZE+1})==8,"late old-folder results cannot install old data;last old physical alias remains covered after new plan retires");
      last.reset();folder={{"new_complete_with_old_alias",current},{"last_release",View(world)}};
    }
    {
      UWorld world(nullptr,nullptr);Configure(world,root/"indexed-absence");const glm::ivec3 ground(-3,0,1);Frames(world,ground,1,true);
      auto escaped=Partial(world,ground,-4);auto &manager=world.BlockWorld.GetChunkManager();
      Require(manager.HasLoadedAirSlice({ground.x,-4,ground.z})&&!manager.HasDecodedTerrainSlice({ground.x,-4,ground.z}),"real indexed absence installs AIR without full decoded authority");
      world.Persistence->CancelAsyncTerrainColumnLoad(world,ground);escaped.clear();ReleaseCancelled(world);Require(!manager.GetResidentTerrainColumnCount(),"indexed absence exact AIR retires on cancel");
    }
    TerrainIoInstallSource retired_world;std::shared_ptr<AsyncIoCredit> escaped_credit;
    {
      UWorld world(nullptr,nullptr);Configure(world,root/"retired-world");const glm::ivec3 ground(-2,0,1);Frames(world,ground);auto &p=*world.Persistence;
      Require(p.RequestAsyncTerrainColumnLoad(world,ground,4545)==TerrainColumnRead::Pending,"retired-world real demand admitted");Wait(world);auto all=p.AsyncChunkIo->DrainLoads();Require(all.size()==4,"retired world returns real physical reads");
      escaped_credit=all.front().readCredit;p.CancelAsyncTerrainColumnLoad(world,ground);all.clear();retired_world=p.ReadTerrainIoInstallSource(world);
      Require(retired_world.reads.io.admitted[0]==1,"world retirement still has actual escaped credit");
    }
    Require(!retired_world.Complete()&&retired_world.reads.world_identity.expired()&&!retired_world.reads.io.owners[0].expired(),"retired world source fails even while old physical IO counter remains alive");
    UWorld replacement(nullptr,nullptr);Require(!replacement.Persistence->IsTerrainIoInstallSourceCurrent(replacement,retired_world),"new world cannot bind retired-world source");escaped_credit.reset();Require(retired_world.reads.io.owners[0].expired(),"last old physical alias releases old counter after IO destruction");
    for(int route=0;route<3;++route)
    {
      UWorld world(nullptr,nullptr),other(nullptr,nullptr);auto &p=*world.Persistence;const auto prior=p.ReadTerrainIoInstallSource(world);
      if(route==0)p.CancelAsyncTerrainColumnLoad(other,{0,0,0});else if(route==1)p.CancelAsyncTerrainColumnLoadsOutsideRadius(other,{0,0,0},0);else p.AbortAsyncChunkIoFor(other,std::chrono::milliseconds(0));
      Require(!p.ReadTerrainIoInstallSource(world).Complete()&&!p.IsTerrainIoInstallSourceCurrent(world,prior),"actual foreign cancel/outside/abort ingress cannot certify original submitting world");
    }
    return {{"schema","terrain-io-install-i06.v1"},{"status","PASS_SCOPED_N11_II_I06_INSTALL_OWNERSHIP"},{"boundary_checks",boundary},{"boundary_data_preserved",data},
      {"formats",lifecycle},{"overlap_modes",overlap},{"retry_modes",retry},{"frame_guards",frames},{"folder_switch",folder},
      {"source_query_count",8},{"source_query_requests",query_attempts},{"strong_owner_counts_unchanged",true},{"model_guards",true},
      {"actual_indexed_absence",true},{"world_retirement_and_last_physical_owner",true},{"foreign_cancel_abort_ingress",true},
      {"source_is_not_global_N",true},{"N11_complete",false},{"whole_N_qualified",false}};
  }
};
}
