#pragma once
#include "Core/Jobs/JobThreadPool.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Core/CatalogThreadReads.h"
#include <thread>

namespace cutum
{
// The caller owns admission/InFlight and keeps populator/completed alive
// through pool join. ChunkPopulateResult transfers buffers,not content pins.
inline void EnqueueCooperativePopulate(UJobThreadPool &pool,
    IUChunkPopulator *populator,const ChunkPopulateRequest &request,
    UCompletedJobQueue<ChunkPopulateResult> *completed)
{
  if(!TerrainSliceInstallDomain::Addressable(request.chunkCoord,CHUNK_SIZE))
    throw std::length_error("Cooperative populate coordinate is unaddressable");
  request.outputSource.PublishPlannedInput(populator->ReadQueuedInputSource(request));
  pool.Enqueue([populator,request=ChunkPopulateRequest(request),completed] {
    UCatalogThreadReadsScope reads;
    ChunkPopulateResult result;
    for(;;)
    {
      if(request.shouldCancel && request.shouldCancel()){result.coord=request.chunkCoord;result.token=request.token;result.discarded=true;break;}
      try {result=populator->Populate(request);break;}
      catch(const std::bad_alloc &){if(!request.outputSource.lifetime)throw;}
      catch(const UBufferBudgetExceeded &){if(!request.outputSource.lifetime)throw;}
      // The same closure keeps the exact captured input until retry or cancel.
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if(request.shouldCancel && request.shouldCancel())result.discarded=true;
    if(const auto &lease=request.outputSource.lifetime)
    {
      result.cooperativeSourceLease=lease;
      result.buffer.RetainCooperativeSourceLease(lease);
      if(result.buffer.GetOwnedAllocationBytes())lease->Publish(result.buffer.GetGenerationColumnWriteSource(),true);
      else lease->ReturnedNoStorage();
    }
    completed->Push(std::move(result));
  });
}
} // namespace cutum
