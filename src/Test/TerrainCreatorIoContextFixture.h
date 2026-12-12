#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"

namespace cutum
{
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
