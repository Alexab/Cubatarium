#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"
namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunCreatorDiskBaseline(const std::filesystem::path &report,bool json,size_t failure_at)
{
  TerrainPublicEditContext context;context.Init();
  UWorld world(nullptr,nullptr);Configure(world);const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh actual legacy disk refusal fixture");world.SetWorldFolderPath(root.string());TerrainIoInstallSourceProbe::Wait(world);
  world.GetChunkStorage().SetWriteFormat(json?ChunkWriteFormat::Json:ChunkWriteFormat::Binary);
  std::vector<std::pair<std::filesystem::path,glm::ivec3>> expected;
  for(size_t i=0;i<failure_at;++i){const glm::ivec3 coord(-7+int(i),0,5);UChunk chunk(coord);chunk.SetBlockLocal({1,1,1},8);Require(world.GetChunkStorage().SaveChunk(coord,chunk,root.string(),*world.BlockRegistry),"save owned actual legacy frame before input scan");expected.push_back({world.GetChunkStorage().ChunkFilePath(root.string(),coord,json?ChunkDiskFormat::Json:ChunkDiskFormat::Binary),coord});}
  std::sort(expected.begin(),expected.end(),[](const auto &a,const auto &b){return a.first<b.first;});
  Session op;op.BeginLoad(world,root.string());op.ChunkScanCursor=std::filesystem::directory_iterator(root/"chunks");Require(op.ScanChunkFilesBatch(1000)&&op.ChunkFiles.size()==failure_at,"actual complete finite file input source");std::sort(op.ChunkFiles.begin(),op.ChunkFiles.end());
  const auto cell=expected.back().second*CHUNK_SIZE+glm::ivec3(1);auto &manager=world.BlockWorld.GetChunkManager();size_t witnesses=0;std::optional<observation::Scope> recovery;manager.SetBeforeChunkAllocationFn([&]{if(++witnesses==failure_at){recovery.emplace(0);throw std::bad_alloc{};}});UNullProgressSink sink;op.HandlePhaseLoadChunks(world,sink,int(failure_at));const auto recovery_requests=observation::Snapshot().attempts;recovery.reset();manager.SetBeforeChunkAllocationFn({});Require(recovery_requests==0,"temporary allocation recovery returns without new allocation");
  Require(witnesses==failure_at&&world.BlockWorld.GetBlock(cell)==0&&op.ChunkFilesRead==failure_at-1,"actual legacy cold allocation refused without committing current file");
  for(size_t i=0;i+1<expected.size();++i)Require(world.BlockWorld.GetBlock(expected[i].second*CHUNK_SIZE+glm::ivec3(1))==8,"earlier accepted file data preserved");
  const bool preserved=op.ChunkFiles.size()==failure_at&&op.ChunkFileIndex==failure_at-1;
  Json out={{"status",preserved?"PASS_LEGACY_FILE_INPUT_RETAINED":"OBSERVED_LEGACY_FILE_INPUT_SKIPPED"},{"actual_allocation_refusal",true},{"candidate_paths_after",op.ChunkFiles.size()},{"candidate_index_after",op.ChunkFileIndex},{"files_read_after",op.ChunkFilesRead},{"current_file_preserved",preserved},{"actual_data_after",world.BlockWorld.GetBlock(cell)},{"C06_complete",false}};
  out["ordinary_recovery_allocations"]=recovery_requests;out["format"]=json?"json":"binary";out["failure_at"]=failure_at;out["earlier_data_preserved"]=true;
  if(preserved){op.HandlePhaseLoadChunks(world,sink,int(failure_at));Require(world.BlockWorld.GetBlock(cell)==8&&op.ChunkFilesRead==failure_at,"same actual file retries automatically");out["same_file_retry"]=true;}
  op.Cancel();return out;
}
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunCreatorDiskRecovery(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"J04_complete",false}};
  for(int format=0;format<2;++format)for(size_t failure_at=1;failure_at<=2;++failure_at)
  {
    auto row=RunCreatorDiskBaseline(report.string()+"-"+std::to_string(format)+"-"+std::to_string(failure_at),format!=0,failure_at);Require(row["status"]=="PASS_LEGACY_FILE_INPUT_RETAINED","all actual legacy allocation refusals must retain current file");out["cases"].push_back(row);
  }
  {
    TerrainPublicEditContext context;context.Init();UWorld w(nullptr,nullptr);Configure(w);const auto root=std::filesystem::path(report.string()+"-invalid.data");Require(std::filesystem::create_directories(root/"chunks"),"fresh invalid-name fixture");w.SetWorldFolderPath(root.string());TerrainIoInstallSourceProbe::Wait(w);std::ofstream(root/"chunks"/"invalid.cchunk")<<"owned invalid name";
    Session op;op.BeginLoad(w,root.string());op.ChunkScanCursor=std::filesystem::directory_iterator(root/"chunks");Require(op.ScanChunkFilesBatch(1000)&&op.ChunkFiles.size()==1,"actual invalid filename input candidate");UNullProgressSink sink;op.HandlePhaseLoadChunks(w,sink,1);Require(op.ChunkFiles.empty()&&!op.ChunkFilesRead&&!w.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"original invalid filename policy unchanged");op.Cancel();out["invalid_filename_retired"]=true;
  }
  out["status"]="PASS_COOPERATIVE_LEGACY_FILE_AUTOMATIC_RETRY_ONLY";return out;
}
}
