#pragma once
#include "Test/TerrainCreatorIoContextFixture.h"
namespace cutum
{
inline nlohmann::json TerrainIoInstallSourceProbe::RunCreatorIoAsync(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"I04_complete",false},{"C05_complete",false}};
  TerrainPublicEditContext context;using Kind=TerrainCreationProducerKind;using Probe=TerrainCreatorGenerationContextProbe;
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    context.Init();Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual async creator content");
    const auto root=std::filesystem::path(report.string()+".data");const glm::ivec3 coord(-7,0,5),cell=coord*CHUNK_SIZE+glm::ivec3(1);
    const auto prepare=[&](UWorld &w,const std::string &name){Probe::Prepare(w,root/name,coord);auto s=w.GetProceduralSettings();s.AsyncChunkIo=true;w.SetProceduralSettings(s);w.InitStreamerCallbacks();w.Streaming->GetStreamer()->SetRequiredDataDomain(coord,0,true);};
    const auto save=[&](UWorld &w,glm::ivec3 c,bool geometry,const std::string *folder=nullptr){UChunk chunk(c);if(geometry)chunk.SetBlockLocal({1,1,1},8);Require(w.GetChunkStorage().SaveChunk(c,chunk,folder?*folder:w.GetWorldFolderPath(),*w.BlockRegistry),"save owned actual async input");};
    const auto request=[&](UWorld &w,glm::ivec3 c,uint64_t id=4242){Require(w.Persistence->RequestAsyncTerrainColumnLoad(w,c,id)==TerrainColumnRead::Pending,"actual pending owner admission");Wait(w);};
    const auto bound=[&](UWorld &w,bool expected){auto &p=*w.Persistence;bool okay=true;size_t rows=0,attempts=SIZE_MAX;{observation::Scope refuse(0);p.AsyncChunkIo->CompletedLoads.InspectValues([&](const auto &v){const auto refs=v.readCredit.use_count(),cancels=v.cancellation.use_count();for(int i=0;i<8;++i)okay&=p.AsyncChunkIo->IsTerrainLoadResultBound(v,p,*p.ChunkStorage,*w.BlockRegistry)==expected&&v.readCredit.use_count()==refs&&v.cancellation.use_count()==cancels;++rows;});attempts=observation::Snapshot().attempts;}Require(rows&&okay&&attempts==0,"passive exact delivery binding reads allocate0 and preserve strong owners");return rows*8;};
    Json geometry_rows=Json::array();
    for(int format=0;format<2;++format)
    {
      UWorld w(nullptr,nullptr);prepare(w,format?"json":"binary");w.GetChunkStorage().SetWriteFormat(format?ChunkWriteFormat::Json:ChunkWriteFormat::Binary);save(w,coord,true);request(w,coord);const auto delivery_queries=bound(w,true);
      auto &m=w.BlockWorld.GetChunkManager();size_t witnesses=0,queries=0;bool okay=true;m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=Probe::Witness(m,Kind::Io,queries);});w.Persistence->TickAsyncChunkIo(w,1,1000.0);m.SetBeforeChunkAllocationFn({});
      Require(witnesses==1&&okay&&queries==8&&w.BlockWorld.GetBlock(cell)==8&&m.HasDecodedTerrainSlice(coord)&&m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual owned geometry Io context before allocation");
      geometry_rows.push_back({{"format",format},{"delivery_queries",delivery_queries},{"preallocation_queries",queries},{"ordinary_query_allocations",0},{"actual_cell",8}});
    }
    pass("A01",geometry_rows);
    for(int kind=0;kind<2;++kind)
    {
      UWorld w(nullptr,nullptr);prepare(w,kind?"absent":"decoded-air");save(w,kind?coord+glm::ivec3(0,1,0):coord,kind!=0);request(w,coord);const auto queries=bound(w,true);auto &m=w.BlockWorld.GetChunkManager();
      using Boundary=TerrainSyncAirAllocationBoundary;Boundary::Manager=&m;Boundary::Coord=coord;Boundary::Seen=Boundary::Good=Boundary::Reading=false;Boundary::NestedRequests=0;
      struct Reset {~Reset(){observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;}} reset;
      observation::BeforeAttempt=&Boundary::Observe;w.Persistence->TickAsyncChunkIo(w,1,1000.0);observation::BeforeAttempt=nullptr;Boundary::Manager=nullptr;
      Require(Boundary::Seen&&Boundary::Good&&Boundary::NestedRequests==0&&m.HasLoadedAirSlice(coord)&&m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual owned AIR Io context before allocation");
      Require(kind?!m.HasDecodedTerrainSlice(coord):m.HasDecodedTerrainSlice(coord),"known absence does not mint full decode");
      pass(kind?"A03":"A02",{{"delivery_queries",queries},{"AIR_preallocation_witness",true},{"explicit_decoded",m.HasDecodedTerrainSlice(coord)},{"ordinary_query_allocations",0}});
    }
    Json replacements=Json::array();
    for(int kind=0;kind<2;++kind)
    {
      UWorld w(nullptr,nullptr);prepare(w,kind?"swapped-credits":"replaced-payload");save(w,coord,true);request(w,coord);const auto other=coord+glm::ivec3(-2,0,0);
      if(kind){save(w,other,true);request(w,other,4243);}auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto values=io.DrainLoads();Require(values.size()==size_t(kind?2:1),"actual outputs selected for identity controls");
      if(kind)std::swap(values[0].readCredit,values[1].readCredit);
      else {auto *same_object=values[0].decodedBuffer.get();UChunkBuffer copy=*same_object;*same_object=std::move(copy);Require(values[0].decodedBuffer.get()==same_object&&same_object->HasDecodedTerrainFrame(coord),"real in-place valid decoded payload replacement");}
      io.RequeueLoads(std::move(values));bound(w,false);auto &m=w.BlockWorld.GetChunkManager();size_t witnesses=0;bool unknown=true;
      m.SetBeforeChunkAllocationFn([&]{++witnesses;const auto s=m.ReadTerrainCreationSource();unknown&=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});p.TickAsyncChunkIo(w,2,1000.0);m.SetBeforeChunkAllocationFn({});
      Require(witnesses==size_t(kind?2:1)&&unknown&&w.BlockWorld.GetBlock(cell)==8&&(!kind||w.BlockWorld.GetBlock(other*CHUNK_SIZE+glm::ivec3(1))==8),"identity controls preserve actual data without supported producer context");
      replacements.push_back({{"kind",kind},{"actual_data_retained",true},{"context_rejected",true},{"witnesses",witnesses}});
    }
    pass("A04",replacements);
    {
      UWorld w(nullptr,nullptr);prepare(w,"generic");save(w,coord,true);request(w,coord);auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto original=io.DrainLoads();Require(original.size()==1,"actual authorized output kept during generic control");
      const auto &state=p.PendingAsyncColumnLoadSlices.at(coord);const auto folder=(root/"generic-other-input").string();Require(std::filesystem::create_directories(folder),"owned generic input folder");save(w,coord,true,&folder);
      Require(io.RequestLoad(coord,*p.ChunkStorage,*w.BlockRegistry,folder,state.token,state.cancellation,state.demand_id),"actual generic read with matching public owner fields");Wait(w);bound(w,false);
      auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();});p.TickAsyncChunkIo(w,1,1000.0);m.SetBeforeChunkAllocationFn({});
      Require(unknown&&w.BlockWorld.GetBlock(cell)==8,"generic same-IO read cannot acquire private producer authorization");io.RequeueLoads(std::move(original));p.TickAsyncChunkIo(w,1,1000.0);Require(io.GetOutstandingLoadCount()==0,"original actual duplicate retires after completed input");
      pass("A05",{{"actual_generic_read_unqualified",true},{"actual_other_folder",true},{"matching_public_fields_insufficient",true},{"actual_data_retained",true}});
    }
    Json dispositions=Json::array();
    for(int kind=0;kind<3;++kind)
    {
      UWorld w(nullptr,nullptr);prepare(w,"disposition-"+std::to_string(kind));save(w,coord,true);request(w,coord);auto &p=*w.Persistence;auto &m=w.BlockWorld.GetChunkManager();
      if(kind==0)w.Streaming->GetChunkGenTokens().Bump(coord);
      if(kind==1)p.CancelAsyncTerrainColumnLoad(w,coord);
      if(kind==2)p.TickAsyncChunkIo(w,1,1000.0,size_t{0});else p.TickAsyncChunkIo(w,1,1000.0);
      const auto s=m.ReadTerrainCreationSource();Require(!m.GetResidentTerrainColumnCount()&&s.declarations[0]==0&&s.declarations[1]==0&&s.producer_kind==Kind::None,"actual stale/cancel/park input creates no terrain context");
      if(kind==2){Require(p.AsyncChunkIo->GetLoadResultQueueDepth()==1,"actual pressure parks exact output");p.TickAsyncChunkIo(w,1,1000.0);Require(w.BlockWorld.GetBlock(cell)==8&&m.ReadTerrainCreationSource().ProducerContextComplete(),"parked input resumes with known producer");}
      dispositions.push_back({{"kind",kind},{"no_cold_creation_before_disposition",true},{"original_work_preserved",true}});
    }
    {
      UWorld b(nullptr,nullptr),a(nullptr,nullptr);prepare(b,"foreign-manager-b");prepare(a,"foreign-manager-a");save(b,coord,true);request(b,coord);
      const auto sequence=b.Persistence->PendingAsyncColumnLoadSlices.at(coord).token.sequence;auto &tokens=a.Streaming->GetChunkGenTokens();
      for(int i=0;i<16&&tokens.Current(coord).sequence<sequence;++i)tokens.Bump(coord);
      Require(tokens.Current(coord).sequence==sequence,"actual token numbers aligned without fabricating a token");
      std::swap(a.Streaming,b.Streaming);
      struct Restore {UWorld &a,&b;~Restore(){std::swap(a.Streaming,b.Streaming);}} restore{a,b};
      auto &m=b.BlockWorld.GetChunkManager();bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});
      b.Persistence->TickAsyncChunkIo(b,1,1000.0);m.SetBeforeChunkAllocationFn({});
      Require(unknown&&b.BlockWorld.GetBlock(cell)==8&&!m.ReadTerrainCreationSource().ProducerContextComplete(),"actual foreign ingress manager cannot certify current world input despite equal token numbers");
      dispositions.push_back({{"kind",3},{"actual_foreign_ingress_rejected",true},{"actual_data_retained",true},{"original_work_preserved",true}});
    }
    pass("A06",dispositions);
    {
      UWorld w(nullptr,nullptr);prepare(w,"refusal");save(w,coord,true);request(w,coord);auto &p=*w.Persistence;auto &m=w.BlockWorld.GetChunkManager();size_t queries=0;bool okay=false,refused=false;
      m.SetBeforeChunkAllocationFn([&]{okay=Probe::Witness(m,Kind::Io,queries);throw std::bad_alloc{};});try{p.TickAsyncChunkIo(w,1,1000.0);}catch(const std::bad_alloc &){refused=true;}m.SetBeforeChunkAllocationFn({});
      Require(refused&&okay&&queries==8&&p.AsyncChunkIo->GetOutstandingLoadCount()==1&&p.AsyncChunkIo->GetLoadResultQueueDepth()==1&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete(),"actual async refusal preserves known context and output");bound(w,true);p.TickAsyncChunkIo(w,1,1000.0);Require(w.BlockWorld.GetBlock(cell)==8,"actual owned async input retries");pass("A07",{{"actual_refusal_retry",true},{"scope_retired",true},{"actual_output_preserved",true}});
    }
    const auto sizes=UAsyncChunkIO::ReadLoadDeliveryLayout();const auto base=ReadTerrainCreatorSourceLayout();
    Require(base["manager_bytes"]==(1064+64)&&base["world_bytes"]==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&base["record_payload_bytes"]==240,"priced fixed-owner prewrite bound;record layout unchanged");
    pass("A08",{{"credit_bytes",sizes[0]},{"load_job_bytes",sizes[1]},{"load_result_bytes",sizes[2]},{"buffer_storage_bytes",sizes[3]},{"io_object_bytes",sizeof(UAsyncChunkIO)},{"base",base},{"new_heap_allocations_for_binding",0},{"new_queues",0},{"read_slot_cap",UAsyncChunkIO::kMaxOutstandingLoads}});
    out["status"]="PASS_C05_I04_ACTUAL_ASYNC_IO_CONTEXTS_ONLY";
  }
  catch(const std::exception &error){observation::BeforeAttempt=nullptr;TerrainSyncAirAllocationBoundary::Manager=nullptr;out["exception"]=error.what();}
  return out;
}
}
