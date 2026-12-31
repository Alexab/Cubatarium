#pragma once
#include "Core/Jobs/JobThreadPool.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "Diagnostics/MemoryAccounting/CatalogThreadReads.h"
#include "Diagnostics/MemoryAccounting/CooperativeSettingsStorage.h"
#include <thread>
#include <optional>

namespace cutum
{
struct CooperativePopulateDispatch
{
  struct Input
  {
    // Release credit after the request, even on cancellation before dispatch.
    CooperativeSettingsStorage::Credit credit;
    ChunkPopulateRequest value;
    explicit Input(const ChunkPopulateRequest &r):value(r) { credit.Bind(value.settings); }
    Input(const Input &other):Input(other.value) {}
    Input(Input &&)=default;
  };
  static_assert(std::is_nothrow_move_constructible_v<Input>);
  IUChunkPopulator *populator;
  Input input;
  UCompletedJobQueue<ChunkPopulateResult> *completed;

  void operator()() const
  {
    const auto &request=input.value;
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
  }
};

struct CooperativeDispatchStorage
{
  JobThreadPoolSnapshot pool{};
  size_t queueBytes{}, requestBytes{}, pendingBytes{}, activeUpper{};
};

inline std::optional<CooperativeDispatchStorage> InspectCooperativeDispatch(
    const UJobThreadPool &pool, const IUChunkPopulator *populator,
    const UCompletedJobQueue<ChunkPopulateResult> *completed)
{
  CooperativeDispatchStorage out{};
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using Wrapper=std::_Func_impl_no_alloc<CooperativePopulateDispatch,void>;
  static_assert(std::_Is_large<Wrapper>);
  out.requestBytes=sizeof(Wrapper);
#else
  return std::nullopt;
#endif
  bool valid=true;
  pool.InspectPendingJobs([&](const std::function<void()> &fn) {
    const auto *job=fn.target<CooperativePopulateDispatch>();
    if (!job || !populator || job->populator!=populator || !completed || job->completed!=completed)
      valid=false;
  },[&](JobThreadPoolSnapshot state,size_t bytes) {
    out.pool=state;
    out.queueBytes=bytes;
  });
  // Returning workers may still own the wrapper. Settings text is charged
  // separately by Input::credit and is not included in this allocation.
  if (!valid || !out.pool.workers || out.pool.active>out.pool.workers ||
      out.pool.active>SIZE_MAX/out.requestBytes ||
      out.pool.pending>SIZE_MAX/out.requestBytes-out.pool.active) return std::nullopt;
  out.pendingBytes=out.pool.pending*out.requestBytes;
  out.activeUpper=out.pool.active*out.requestBytes;
  return out;
}

// The caller owns admission/InFlight and keeps populator/completed alive
// through pool join. ChunkPopulateResult transfers buffers,not content pins.
inline void EnqueueCooperativePopulate(UJobThreadPool &pool,
    IUChunkPopulator *populator,const ChunkPopulateRequest &request,
    UCompletedJobQueue<ChunkPopulateResult> *completed)
{
  if(!TerrainSliceInstallDomain::Addressable(request.chunkCoord,CHUNK_SIZE))
    throw std::length_error("Cooperative populate coordinate is unaddressable");
  CooperativeSettingsStorage::Scheduling scheduling;
  request.outputSource.PublishPlannedInput(populator->ReadQueuedInputSource(request));
  pool.Enqueue(CooperativePopulateDispatch{populator,CooperativePopulateDispatch::Input(request),completed});
}
} // namespace cutum
