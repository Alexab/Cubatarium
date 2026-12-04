#pragma once
#include "Core/Jobs/JobThreadBudget.h"
#include "WorldGen/Core/CooperativePopulateDispatch.h"
#include <atomic>

namespace cutum
{
struct CooperativeParallelGenState
{
  std::unique_ptr<UPipelineChunkPopulator> Populator;
  UObjectLibrary *PopulatorObjectLibrary{};
  const UBlockRegistry *PopulatorRegistry{};
  UCompletedJobQueue<ChunkPopulateResult> Completed;
  size_t InFlight{};
  std::atomic<bool> Cancelled{false};
  // Declared last: joining the pool precedes destruction of every object
  // referenced by its closures, including the completion queue and stop flag.
  UJobThreadPool Pool;
  CooperativeParallelGenState():Pool(ComputeWorkerThreadCount(JobPoolKind::CoopGeneration),"CoopGeneration")
  {Completed.ReserveStorage(GenerationColumnSourceBank::Capacity);}
  ~CooperativeParallelGenState(){Cancelled.store(true,std::memory_order_release);Pool.CancelPendingJobs();}
};
}
