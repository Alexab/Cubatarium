#pragma once
#include "Test/TerrainCreatorIoAsyncFixture.h"
#include "Test/MemberCallbackStorageFixture.h"
namespace cutum
{
inline nlohmann::json TerrainIoInstallSourceProbe::RunCreatorIoControls(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"I05_complete",false},{"C05_complete",false}};
  TerrainPublicEditContext context;using Kind=TerrainCreationProducerKind;using Probe=TerrainCreatorGenerationContextProbe;
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    context.Init();Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual control input content");
    const auto root=std::filesystem::path(report.string()+".data");const glm::ivec3 coord(-7,0,5),cell=coord*CHUNK_SIZE+glm::ivec3(1);
    const auto prepare=[&](UWorld &w,const char *label){Probe::Prepare(w,root/label,coord);auto s=w.GetProceduralSettings();s.AsyncChunkIo=true;w.SetProceduralSettings(s);w.InitStreamerCallbacks();w.Streaming->GetStreamer()->SetRequiredDataDomain(coord,0,true);UChunk chunk(coord);chunk.SetBlockLocal({1,1,1},8);Require(w.GetChunkStorage().SaveChunk(coord,chunk,w.GetWorldFolderPath(),*w.BlockRegistry),"save owned actual control frame");Require(w.Persistence->RequestAsyncTerrainColumnLoad(w,coord,4242)==TerrainColumnRead::Pending,"actual pending owner for control");Wait(w);};
    {
      UWorld w(nullptr,nullptr);prepare(w,"duplicate");auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;const auto &state=p.PendingAsyncColumnLoadSlices.at(coord);
      Require(io.RequestTerrainLoad(p,coord,*p.ChunkStorage,*w.BlockRegistry,p.WorldFolderPath,state.token,state.cancellation,state.demand_id,false,false),"second real authorized read for same pending input");Wait(w);Require(io.GetOutstandingLoadCount()==2&&io.GetLoadResultQueueDepth()==2,"two actual distinct physical delivery credits");
      io.CompletedLoads.InspectValues([&](const auto &v){Require(io.IsTerrainLoadResultBound(v,p,*p.ChunkStorage,*w.BlockRegistry),"both real delivery signatures bound");});
      p.TickAsyncChunkIo(w,1,1000.0);Require(w.BlockWorld.GetBlock(cell)==8&&io.GetOutstandingLoadCount()==1,"first actual result completes input while duplicate stays ready");w.BlockWorld.SetBlock(cell,7);auto &m=w.BlockWorld.GetChunkManager();const auto before=m.ReadTerrainCreationSource();
      p.TickAsyncChunkIo(w,1,1000.0);const auto after=m.ReadTerrainCreationSource();Require(w.BlockWorld.GetBlock(cell)==7&&io.GetOutstandingLoadCount()==0&&after.revision==before.revision&&after.declarations==before.declarations,"duplicate retires without replay,creation or extra producer context");
      pass("R04",{{"actual_deliveries",2},{"newer_edit_preserved",true},{"no_duplicate_creation_or_context",true},{"all_original_credits_retired",true}});
    }
    for(int kind=0;kind<2;++kind)
    {
      UWorld w(nullptr,nullptr);prepare(w,kind?"missing-frame":"foreign-frame");auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto values=io.DrainLoads();Require(values.size()==1,"one real frame selected for source omission");
      auto original=std::move(values[0].decodedBuffer);Require(original&&original->HasDecodedTerrainFrame(coord),"original actual valid input retained for diagnostic control");
      if(!kind){const auto other=coord+glm::ivec3(1,0,0);UChunk chunk(other);chunk.SetBlockLocal({1,1,1},8);UBinaryChunkSerializer codec;values[0].decodedBuffer=std::make_unique<UChunkBuffer>(codec.Deserialize(codec.Serialize(other,chunk).bytes,other,*w.BlockRegistry));Require(values[0].decodedBuffer->HasDecodedTerrainFrame(other)&&!values[0].decodedBuffer->HasDecodedTerrainFrame(coord),"real codec-valid foreign coordinate");}
      Require(!io.IsTerrainLoadResultBound(values[0],p,*p.ChunkStorage,*w.BlockRegistry),"foreign/missing frame cannot qualify original delivery");io.RequeueLoads(std::move(values));auto &m=w.BlockWorld.GetChunkManager();
      p.TickAsyncChunkIo(w,1,1000.0);const auto s=m.ReadTerrainCreationSource();
      Require(!m.HasLoadedTerrainSlice(coord)&&!m.GetResidentTerrainColumnCount()&&s.declarations[0]==0&&s.declarations[1]==0&&p.IsTerrainColumnDiskLoadPending(coord),"rejected frame creates no cold terrain and preserves actual retry intent");
      Require(original->HasDecodedTerrainFrame(coord)&&original->GetBlock(cell)==8,"held original actual input unchanged");
      pass(kind?"R06":"R05",{{"delivery_qualification_rejected",true},{"cold_creations",0},{"actual_pending_retry_preserved",true},{"original_input_preserved",true}});
      p.CancelAsyncTerrainColumnLoad(w,coord);Wait(w);p.TickAsyncChunkIo(w,1,1000.0);
    }
    {
      UWorld w(nullptr,nullptr);prepare(w,"missing-credit");auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;auto values=io.DrainLoads();Require(values.size()==1,"actual missing-credit message");auto held_credit=std::move(values[0].readCredit);
      Require(held_credit&&!io.IsTerrainLoadResultBound(values[0],p,*p.ChunkStorage,*w.BlockRegistry),"absent credit cannot qualify delivery");io.RequeueLoads(std::move(values));auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();});
      p.TickAsyncChunkIo(w,1,1000.0);m.SetBeforeChunkAllocationFn({});Require(unknown&&w.BlockWorld.GetBlock(cell)==8&&!m.ReadTerrainCreationSource().ProducerContextComplete()&&io.GetOutstandingLoadCount()==1,"missing-credit valid data preserved under unsupported context while original credit remains owned");held_credit.reset();Require(io.GetOutstandingLoadCount()==0,"last actual held credit retired");
      pass("R07",{{"missing_credit_rejected",true},{"actual_data_retained",true},{"unsupported_before_creation",true},{"actual_held_owner_retired",true}});
    }
    {
      UWorld w(nullptr,nullptr);prepare(w,"missing-ingress");auto &p=*w.Persistence;auto &io=*p.AsyncChunkIo;io.CompletedLoads.InspectValues([&](const auto &v){Require(io.IsTerrainLoadResultBound(v,p,*p.ChunkStorage,*w.BlockRegistry),"actual original delivery bound before consumer omission");});
      CallbackRootSourceProbe::DropStreamer(w);Require(w.Streaming&&!w.Streaming->GetStreamer(),"actual current ingress owner removed");auto &m=w.BlockWorld.GetChunkManager();bool unknown=false;
      m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete();});p.TickAsyncChunkIo(w,1,1000.0);m.SetBeforeChunkAllocationFn({});
      Require(unknown&&w.BlockWorld.GetBlock(cell)==8&&!m.ReadTerrainCreationSource().ProducerContextComplete()&&io.GetOutstandingLoadCount()==0,"missing ingress retains actual valid data but cannot qualify producer context");pass("R08",{{"actual_delivery_still_bound",true},{"actual_ingress_missing",true},{"actual_data_retained",true},{"context_unqualified",true}});
    }
    out["status"]="PASS_C05_I05_REMAINING_IO_CONTROLS_ONLY";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
