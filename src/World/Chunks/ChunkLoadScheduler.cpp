#include "World/Chunks/ChunkLoadScheduler.h"
#include "World/Chunks/TerrainIngressSource.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "App/Platform/Log.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/WorldColumnRequestId.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include <typeinfo>
#include "WorldGen/Core/CatalogThreadReads.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/PopulationAllocatorObserver.h"
#include "WorldGen/Core/PopulationScratchBudget.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

namespace cutum
{

namespace
{

// Destruction is in reverse member order. The task (including catalog pins
// and settings) must be gone before another pool can reuse its work slot.
struct GenerationDispatch
{
  const UChunkLoadScheduler *owner;
  std::shared_ptr<void> slot;
  std::shared_ptr<void> task;
  void (*invoke)(void *);

  template<class Task>
  GenerationDispatch(const UChunkLoadScheduler *scheduler, std::shared_ptr<void> credit,
                     std::shared_ptr<Task> job) noexcept
      : owner(scheduler), slot(std::move(credit)), task(std::move(job)),
        invoke([](void *p) { (*static_cast<Task *>(p))(); }) {}
  void operator()() const { invoke(task.get()); }
};

size_t StringCapacityCharge(const std::string &value)
{
  const auto data=reinterpret_cast<uintptr_t>(value.data());
  const auto object=reinterpret_cast<uintptr_t>(&value);
  return data>=object && data-object<sizeof(value) ? 0 : value.capacity()+1;
}
size_t SettingsStringCapacity(const ProceduralSettings &settings)
{
  size_t charge=0;
  for(const auto *value:{&settings.SeedText,&settings.WorldGenPackId,&settings.WorldGenPresetId}) {
    const size_t next=StringCapacityCharge(*value);
    if(next>std::numeric_limits<size_t>::max()-charge) return std::numeric_limits<size_t>::max();
    charge+=next;
  }
  return charge;
}

size_t FreshSettingsTextBound(const ProceduralSettings &settings)
{
  size_t bytes=0;
  const size_t inline_capacity=std::string{}.capacity();
  for(const auto *value:{&settings.SeedText,&settings.WorldGenPackId,&settings.WorldGenPresetId}) {
    if(value->size()<=inline_capacity) continue;
    // MSVC xstring::_Construct starts from SSO and _Calculate_growth rounds
    // char capacity with mask15. It copies size(), never caller reserve().
#ifdef _MSVC_STL_VERSION
    const size_t capacity=value->size()|size_t{15};
    if(capacity==std::numeric_limits<size_t>::max()) return capacity;
    NameStorageEnvelope envelope{0,true,false};
    const size_t next=NameStorageBufferRequest(capacity+1,1,envelope);
    if(envelope.overflow) return SIZE_MAX;
#else
    // Conservative fresh-copy envelope for the other supported desktop STLs.
    if(value->size()>=std::numeric_limits<size_t>::max()/2) return std::numeric_limits<size_t>::max();
    const size_t next=2*(value->size()+1);
#endif
    if(next>std::numeric_limits<size_t>::max()-bytes) return std::numeric_limits<size_t>::max();
    bytes+=next;
  }
  return bytes;
}

bool IsWorldColumnSourceTraceEnabled()
{
  return WorldColumnSourceTraceEnabled();
}

void LogProceduralRequest(const char *outcome, glm::ivec3 coord,
                          uint64_t request_id, uint64_t demand_id,
                          const std::string &details = {})
{
  if (!IsWorldColumnSourceTraceEnabled())
  {
    return;
  }
  std::string message =
      "source=procedural outcome=" + std::string(outcome) + " coord=(" +
      std::to_string(coord.x) + ",0," + std::to_string(coord.z) +
      ") request_id=" + std::to_string(request_id) +
      " demand_id=" + std::to_string(demand_id);
  if (!details.empty())
  {
    message += " " + details;
  }
  CubatariumLogInfo("WorldColumnSource", message);
}

struct PopulationBufferWorkingSample
{
  size_t output{}, live{}, ready{}, ready_capacity{}, ready_backing{}, ready_in_budget{};

  nlohmann::json ToJson() const
  {
    return {{"output_requested_bytes", output}, {"live_budget_requested_bytes", live},
            {"ready_count", ready}, {"ready_capacity", ready_capacity},
            {"ready_requested_bytes", ready_backing}, {"ready_in_budget_requested_bytes", ready_in_budget},
            {"buffer_union_requested_bytes", live + (ready_backing - ready_in_budget)}};
  }
};

class GenerationWorkingStorageObserver final : public PopulationAllocatorObserver
{
public:
  static constexpr unsigned Single = 1;
  static constexpr unsigned ReadyOverlap = 2;

  GenerationWorkingStorageObserver(const UChunkLoadScheduler &scheduler,
                                   const UBufferAllocationBudget &budget)
      : Scheduler(scheduler), Budget(budget) {}

  std::optional<PopulationBufferWorkingSample> ReadBacking(const UChunkBuffer &output) const
  {
    if (!output.OwnsStorageIn(Budget))
      return {};
    const size_t bytes = output.GetOwnedAllocationBytes();
    const auto ready = Scheduler.InspectReadyStorage();
    if (!bytes || !ready.live_budget_backing || ready.backing.overflow || ready.ready_budget_backing.overflow)
      return {};
    const size_t live = *ready.live_budget_backing;
    const size_t retained = ready.ready_budget_backing.requested;
    if (retained > ready.backing.requested || retained > live || bytes > live - retained ||
        live > SIZE_MAX - (ready.backing.requested - retained))
      return {};
    return PopulationBufferWorkingSample{bytes, live, ready.ready, ready.capacity,
                                         ready.backing.requested, retained};
  }

  void Inspect(const PopulationAllocatorView &view) override
  {
    Terrain = ReadBacking(view.output);
    Scratch = view.scratch.InspectWorkingStorage();
    if (view.pipeline)
    {
      const auto cache = view.pipeline->InspectRetainedStorage(true);
      CachesSupported = cache.supported && !cache.overflow;
      DensityCache = cache.requests[static_cast<size_t>(PipelineStorageCell::DensityCache)];
      CoarseCache = cache.requests[static_cast<size_t>(PipelineStorageCell::CoarseCache)];
    }
  }

  void Report(const ChunkPopulateResult &result, uint64_t request_id,
              std::atomic<unsigned> &witnesses) const
  {
    if (!Terrain || result.discarded || !result.token.sequence || !Scratch.resident_chunks ||
        !Scratch.metadata_requested_bytes || !Scratch.field_requested_bytes)
      return;
    const auto before_ready = ReadBacking(result.buffer);
    if (!before_ready)
      return;
    const unsigned bit = Terrain->ready_in_budget ? ReadyOverlap : Single;
    if (witnesses.fetch_or(bit, std::memory_order_relaxed) & bit)
      return;
    try
    {
      const nlohmann::json entry{
          {"schema", "generation-working-storage.v1"}, {"request_id", request_id},
          {"token", result.token.sequence}, {"coord", {result.coord.x, result.coord.y, result.coord.z}},
          {"case", bit == ReadyOverlap ? "ready_overlap" : "single"},
          {"terrain", Terrain->ToJson()}, {"before_ready", before_ready->ToJson()},
          {"scratch", {{"resident_chunks", Scratch.resident_chunks}, {"recycled_chunks", Scratch.recycled_chunks},
              {"geometry_chunk_width", sizeof(UChunk)}, {"light_fields", Scratch.light_fields},
              {"metadata_requested_bytes", Scratch.metadata_requested_bytes},
              {"field_requested_bytes", Scratch.field_requested_bytes},
              {"cache_profile_supported", CachesSupported},
              {"density_cache_backing_bytes", DensityCache}, {"coarse_cache_backing_bytes", CoarseCache}}}};
      CubatariumLogInfo("GenerationWorkingStorage", entry.dump());
    }
    catch (const std::bad_alloc &)
    {
      witnesses.fetch_and(~bit, std::memory_order_relaxed);
    }
  }

private:
  const UChunkLoadScheduler &Scheduler;
  const UBufferAllocationBudget &Budget;
  std::optional<PopulationBufferWorkingSample> Terrain;
  UPopulationScratchBudget::WorkingStorage Scratch;
  size_t DensityCache{}, CoarseCache{};
  bool CachesSupported{};
};

} // namespace

UChunkLoadScheduler::UChunkLoadScheduler(IUChunkPopulator &populator,
                                         UChunkGenerationRegistry &tokens,
                                         bool trackBufferRequests)
    : BufferBudget(std::make_shared<UBufferAllocationBudget>(kBufferByteBudget, trackBufferRequests)),
      Populator(populator), Tokens(tokens),
      Pool(ComputeWorkerThreadCount(JobPoolKind::ChunkGeneration),
           "ChunkGeneration")
{
  // The retained-result lease covers queued/running/Ready/Tick owners, so
  // this lossless queue never needs more than these preallocated slots.
  static_assert(GenerationColumnSourceBank::Capacity==kMaxRetainedGenerationResults);
  Completed.ReserveStorage(kMaxRetainedGenerationResults);
}

void UChunkLoadScheduler::SetMarkDirtyFn(MarkChunkDirtyFn fn)
{
  MarkDirty = std::move(fn);
}

void UChunkLoadScheduler::SetColumnMeshDirtyFn(ColumnMeshDirtyFn fn)
{
  ColumnMeshDirty = std::move(fn);
}

bool UChunkLoadScheduler::RequestLoad(glm::ivec3 coord, int priority,
                                      const ProceduralSettings &settings,
                                      glm::ivec2 column_origin,
                                      bool has_column_origin,
                                      uint64_t demand_id)
{
  if (coord.y != 0)
  {
    return false;
  }
  const auto stateIt = States.find(coord);
  if (stateIt != States.end())
  {
    if (stateIt->second.state == ChunkLoadState::Requested)
    {
      const auto queuedIt = QueuedRequests.find(coord);
      if (queuedIt != QueuedRequests.end())
      {
        if (priority == queuedIt->second.priority)
        {
          return true;
        }
        // Re-rank in both directions as the focus moves. Preserve the original
        // request time/settings; resetting them would hide queue wait and make
        // generated columns depend on which camera update happened last.
        PendingRequest updated = queuedIt->second;
        updated.priority = priority;
        updated.queueRevision = NextRequestQueueRevision++;
        Queue.erase(queuedIt->second);
        queuedIt->second = updated;
        RequestPriorities[coord] = priority;
        ++RequestPriorityRefreshCounts[coord];
        Queue.insert(std::move(updated));
        LogProceduralRequest(
            "priority_refreshed", coord, queuedIt->second.requestId,
            demand_id, "state=requested priority=" + std::to_string(priority));
        return true;
      }
    }
    else if (stateIt->second.state == ChunkLoadState::Generating ||
             stateIt->second.state == ChunkLoadState::Ready)
    {
      // Job already running / ready: refresh live priority in either direction
      // so stale near-focus work cannot retain its old commit preference.
      const auto prioIt = RequestPriorities.find(coord);
      if (prioIt != RequestPriorities.end() && priority == prioIt->second)
      {
        return true;
      }
      if (InitialRequestPriorities.find(coord) ==
          InitialRequestPriorities.end())
      {
        InitialRequestPriorities[coord] =
            prioIt != RequestPriorities.end() ? prioIt->second : priority;
      }
      ++RequestPriorityRefreshCounts[coord];
      RequestPriorities[coord] = priority;
      const auto idIt = ActiveRequestIds.find(coord);
      LogProceduralRequest(
          "priority_refreshed", coord,
          idIt != ActiveRequestIds.end() ? idIt->second : 0, demand_id,
          "state=" + std::to_string(static_cast<int>(stateIt->second.state)) +
              " priority=" + std::to_string(priority));
      return true;
    }
    else if (stateIt->second.state != ChunkLoadState::Absent)
    {
      return true;
    }
  }
  if (ActiveTokens.size() >= kMaxActiveGenerationRequests || States.size() >= MetadataCapacity)
  {
    ++CapacityRefused;
    return false;
  }
  const size_t fixed=sizeof(OwnedSettings)+sizeof(ProceduralSettings);
  const size_t text_bound=FreshSettingsTextBound(settings);
  if(text_bound>(std::numeric_limits<size_t>::max()-fixed)/2) return false;
  // Both snapshot and future worker copy are covered before the first copy.
  const size_t initial=fixed+2*text_bound;
  auto reserve=[&](size_t total, size_t additional) {
    SettingsBudget->largest_single=std::max(SettingsBudget->largest_single,total);
    size_t used=SettingsBudget->used.load(std::memory_order_relaxed);
    do {
      const size_t limit=SettingsPayloadLimit();
      if(used>limit || additional>limit-used) { ++CapacityRefused; return false; }
    } while(!SettingsBudget->used.compare_exchange_weak(used,used+additional,std::memory_order_relaxed));
    size_t peak=SettingsBudget->peak.load(std::memory_order_relaxed);
    while(peak<used+additional && !SettingsBudget->peak.compare_exchange_weak(
        peak,used+additional,std::memory_order_relaxed)) {}
    return true;
  };
  if(!reserve(initial,initial)) return false;
  SettingsReservation credit(SettingsBudget,initial);
  auto owned=std::make_shared<OwnedSettings>(settings,std::move(credit));
  // Charge the allocator request, including MSVC large-buffer alignment.
  // The metadata diagnostic below intentionally reports raw capacity only.
  const auto payload=ReadRuntimeTextInputSource(owned->value).payload;
  if(payload.overflow) return false;
  const size_t strings=payload.requested;
  if(strings>(std::numeric_limits<size_t>::max()-fixed)/2) return false;
  const size_t charge=fixed+2*strings; // immutable snapshot and one worker value copy
  if(charge>initial && !reserve(charge,charge-initial)) return false;
  if(charge<initial) SettingsBudget->used.fetch_sub(initial-charge,std::memory_order_relaxed);
  owned->reservation.charge=charge;
  PendingRequest pending;
  pending.coord = coord;
  pending.requestId = IsWorldColumnSourceTraceEnabled()
                          ? NextWorldColumnRequestId()
                          : 0;
  pending.demandId = demand_id;
  pending.priority = priority;
  pending.token = Tokens.EnsureCurrent(coord);
  pending.requestedAt = std::chrono::steady_clock::now();
  pending.queueRevision = NextRequestQueueRevision++;
  pending.settings = std::move(owned);
  pending.columnOrigin = column_origin;
  pending.hasColumnOrigin = has_column_origin;
  const uint64_t request_id = pending.requestId;
  States[coord] = {ChunkLoadState::Requested,pending.token.sequence};
  ActiveTokens[coord] = pending.token;
  if (pending.requestId != 0)
  {
    ActiveRequestIds[coord] = pending.requestId;
  }
  RequestPriorities[coord] = priority;
  InitialRequestPriorities[coord] = priority;
  RequestPriorityRefreshCounts[coord] = 0;
  QueuedRequests[coord] = pending;
  Queue.insert(std::move(pending));
  LogProceduralRequest("requested", coord, request_id, demand_id,
                       "priority=" + std::to_string(priority));
  return true;
}

void UChunkLoadScheduler::Cancel(glm::ivec3 coord, const char *reason)
{
  const auto id_it = ActiveRequestIds.find(coord);
  if (id_it != ActiveRequestIds.end())
  {
    LogProceduralRequest(
        "cancelled", coord, id_it->second, 0,
        "reason=" + std::string(reason ? reason : "cancelled"));
  }
  // Retire this submission before forgetting it: a late computed result must
  // not match a replacement request that reads the registry's current token.
  // Invalidate (or another owner) may already have advanced the registry.
  const auto token_it = ActiveTokens.find(coord);
  if (token_it != ActiveTokens.end())
    Tokens.Retire(coord, token_it->second.sequence);
  const auto state = States.find(coord);
  if (state != States.end()) Tokens.Retire(coord,state->second.sequence);
  States.erase(coord);
  ActiveTokens.erase(coord);
  ActiveRequestIds.erase(coord);
  RequestPriorities.erase(coord);
  InitialRequestPriorities.erase(coord);
  RequestPriorityRefreshCounts.erase(coord);
  EraseQueuedRequest(coord);
}

int UChunkLoadScheduler::CancelPendingOutsideRadius(glm::ivec3 center,
                                                     int radius_chunks)
{
  center.y = 0;
  const int radius = std::max(0, radius_chunks);
  std::vector<glm::ivec3> stale;
  for (const auto &entry : ActiveTokens)
  {
    const glm::ivec3 coord = entry.first;
    const int distance = std::max(std::abs(coord.x - center.x),
                                  std::abs(coord.z - center.z));
    if (distance > radius)
    {
      stale.push_back(coord);
    }
  }
  if (stale.empty())
  {
    return 0;
  }

  const bool trace = IsWorldColumnSourceTraceEnabled();
  for (const glm::ivec3 coord : stale)
  {
    const int distance = std::max(std::abs(coord.x - center.x),
                                  std::abs(coord.z - center.z));
    const auto state_it = States.find(coord);
    const int state = state_it == States.end()
                          ? static_cast<int>(ChunkLoadState::Absent)
                          : static_cast<int>(state_it->second.state);
    const auto priority_it = RequestPriorities.find(coord);
    const int priority = priority_it == RequestPriorities.end()
                             ? 0
                             : priority_it->second;
    const auto initial_it = InitialRequestPriorities.find(coord);
    const int initial_priority = initial_it == InitialRequestPriorities.end()
                                     ? priority
                                     : initial_it->second;
    if (trace)
    {
      const auto id_it = ActiveRequestIds.find(coord);
      LogProceduralRequest(
          "cancelled_out_of_range", coord,
          id_it != ActiveRequestIds.end() ? id_it->second : 0, 0,
          "distance_chunks=" + std::to_string(distance) +
              " radius_chunks=" + std::to_string(radius) +
              " state=" + std::to_string(state) +
              " priority_initial=" + std::to_string(initial_priority) +
              " priority_current=" + std::to_string(priority));
    }
    // Invalidate the token before removing the owner so active worldgen workers
    // can stop at their next cancellation point instead of filling the ready
    // queue with terrain the camera has already left behind.
    Tokens.Retire(coord, ActiveTokens.at(coord).sequence);
    States.erase(coord);
    ActiveTokens.erase(coord);
    ActiveRequestIds.erase(coord);
    RequestPriorities.erase(coord);
    InitialRequestPriorities.erase(coord);
    RequestPriorityRefreshCounts.erase(coord);
    EraseQueuedRequest(coord);
  }
  return static_cast<int>(stale.size());
}

void UChunkLoadScheduler::EraseQueuedRequest(glm::ivec3 coord)
{
  const auto request = QueuedRequests.find(coord);
  if (request == QueuedRequests.end()) return;
  Queue.erase(request->second);
  QueuedRequests.erase(request);
}

void UChunkLoadScheduler::CancelAllPending(
    const std::chrono::milliseconds worker_wait, const char *reason)
{
  if (IsWorldColumnSourceTraceEnabled())
  {
    std::size_t requested = 0;
    std::size_t generating = 0;
    std::size_t ready = 0;
    std::size_t committed = 0;
    for (const auto &entry : States)
    {
      switch (entry.second.state)
      {
      case ChunkLoadState::Requested:
        ++requested;
        break;
      case ChunkLoadState::Generating:
        ++generating;
        break;
      case ChunkLoadState::Ready:
        ++ready;
        break;
      case ChunkLoadState::Committed:
        ++committed;
        break;
      case ChunkLoadState::Absent:
        break;
      }
    }
    const JobThreadPoolSnapshot workers = Pool.GetSnapshot();
    CubatariumLogInfo(
        "WorldColumnSource",
        "source=procedural outcome=shutdown_snapshot reason=" +
            std::string(reason ? reason : "cancelled_all") +
            " requested_n=" + std::to_string(requested) +
            " generating_n=" + std::to_string(generating) +
            " ready_n=" + std::to_string(ready) +
            " committed_n=" + std::to_string(committed) +
            " scheduler_queue_n=" + std::to_string(QueuedRequests.size()) +
            " worker_pending_n=" + std::to_string(workers.pending) +
            " worker_active_n=" + std::to_string(workers.active) +
            " completed_ready_n=" + std::to_string(Completed.Size()));
  }
  for (const auto &entry : ActiveTokens)
  {
    const auto id_it = ActiveRequestIds.find(entry.first);
    LogProceduralRequest(
        "cancelled", entry.first,
        id_it != ActiveRequestIds.end() ? id_it->second : 0, 0,
        "reason=" + std::string(reason ? reason : "cancelled_all"));
  }
  Queue.clear();
  for (const auto &entry : ActiveTokens)
    Tokens.Retire(entry.first,entry.second.sequence);
  for (const auto &entry : States)
  {
    if (entry.second.state == ChunkLoadState::Committed)
      Tokens.Retire(entry.first,entry.second.sequence);
  }
  States.clear();
  MetadataRetirementCursor.reset();
  ActiveTokens.clear();
  ActiveRequestIds.clear();
  RequestPriorities.clear();
  InitialRequestPriorities.clear();
  RequestPriorityRefreshCounts.clear();
  QueuedRequests.clear();
  // Release historical bucket capacity, retaining the same resource owner.
  decltype(QueuedRequests){&MetadataMemory}.swap(QueuedRequests);
  decltype(ActiveTokens){&MetadataMemory}.swap(ActiveTokens);
  decltype(ActiveRequestIds){&MetadataMemory}.swap(ActiveRequestIds);
  decltype(RequestPriorities){&MetadataMemory}.swap(RequestPriorities);
  decltype(InitialRequestPriorities){&MetadataMemory}.swap(InitialRequestPriorities);
  decltype(RequestPriorityRefreshCounts){&MetadataMemory}.swap(RequestPriorityRefreshCounts);
  Pool.CancelPendingJobs();
  (void)Completed.DrainAll();
  if (worker_wait.count() > 0)
  {
    (void)Pool.WaitIdleFor(worker_wait);
  }
  (void)Completed.DrainAll();
}

bool UChunkLoadScheduler::WaitForWorkersIdle(
    const std::chrono::milliseconds timeout)
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  const auto idle=[&] {
    const auto pool=Pool.GetSnapshot();
    return !pool.pending && !pool.active && Queue.empty();
  };
  while (std::chrono::steady_clock::now() < deadline)
  {
    (void)Completed.DrainAll();
    if (idle())
    {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return idle();
}

void UChunkLoadScheduler::ShutdownForProcessExit(
    const std::chrono::milliseconds timeout)
{
  CancelAllPending(std::chrono::milliseconds(0), "process_shutdown");
  Pool.ShutdownForProcessExit(timeout);
  (void)Completed.DrainAll();
}

void UChunkLoadScheduler::Invalidate(glm::ivec3 coord)
{
  const auto current = Tokens.Current(coord);
  Tokens.Retire(coord,current.sequence);
  Cancel(coord, "invalidated");
}

std::optional<UChunkLoadScheduler::DispatchStorage> UChunkLoadScheduler::InspectDispatchStorage() const
{
  DispatchStorage out{};
  out.inlineSize = sizeof(GenerationDispatch);
  bool valid = true;
  Pool.InspectPendingJobs([&](const std::function<void()> &fn) {
    const auto *job = fn.target<GenerationDispatch>();
    if (!job || job->owner != this || !job->task || !job->slot || !job->invoke) valid = false;
  }, [&](JobThreadPoolSnapshot state, size_t bytes) {
    out.workers = state.workers;
    out.pending = state.pending;
    out.active = state.active;
    out.queueBytes = bytes;
    out.retained = GetRetainedGenerationResultCount();
    const auto credits = UPipelineAdmission::Get().ReadReservations();
    // A worker can still be returning after handing off its result.
    if (!state.workers || state.active > state.workers || state.pending > out.retained ||
        out.retained > kMaxRetainedGenerationResults || state.pending > credits.work_slots ||
        state.pending > credits.work_slot_limit) valid = false;
  });
  if (!valid) return std::nullopt;
  return out;
}

bool UChunkLoadScheduler::ScheduleWorker(
    const PendingRequest &request, const int generation_start_cap_per_frame)
{
  if (!HasResultCapacity())
    return false;
  size_t retained = RetainedResults->load(std::memory_order_relaxed);
  do
  {
    if (retained >= kMaxRetainedGenerationResults) return false;
  } while (!RetainedResults->compare_exchange_weak(retained,retained+1,
      std::memory_order_relaxed));
  std::shared_ptr<ResultSlotGuard> result_slot;
  try { result_slot = std::allocate_shared<ResultSlotGuard>(USharedCountingAllocator<ResultSlotGuard>{ControlMemory}); }
  catch(...) { RetainedResults->fetch_sub(1,std::memory_order_relaxed); throw; }
  result_slot->count = RetainedResults;
  result_slot->source=GenerationSources;
  result_slot->ticket=GenerationSources->Acquire(typeid(Populator)==typeid(UPipelineChunkPopulator));
  if (!UPipelineAdmission::Get().TryAcquireWorkSlot()) return false;
  struct WorkSlotGuard
  {
    ~WorkSlotGuard() { UPipelineAdmission::Get().ReleaseWorkSlot(); }
  };
  std::shared_ptr<WorkSlotGuard> work_slot;
  try { work_slot = std::allocate_shared<WorkSlotGuard>(USharedCountingAllocator<WorkSlotGuard>{ControlMemory}); }
  catch(...) { UPipelineAdmission::Get().ReleaseWorkSlot(); throw; }
  struct WorkerInput
  {
    // This member order, unlike lambda capture order, guarantees that settings
    // credit outlives the actual worker copy even if every other owner retires.
    std::shared_ptr<const OwnedSettings> owner;
    ChunkPopulateRequest value;
  };
  WorkerInput worker_input{request.settings,{}};
  auto &populateRequest=worker_input.value;
  populateRequest.chunkCoord = request.coord;
  populateRequest.token = request.token;
  populateRequest.settings = request.settings->value;
  populateRequest.columnOrigin = request.columnOrigin;
  populateRequest.hasColumnOrigin = request.hasColumnOrigin;
  const glm::ivec3 coord = request.coord;
  const uint64_t start_sequence = request.token.sequence;
  populateRequest.shouldCancel = [this, coord, start_sequence]()
  { return Tokens.Current(coord).sequence != start_sequence; };
  populateRequest.content = CaptureWorldGenContentSnapshot();
  populateRequest.outputSource={ResultSources,result_slot->ticket};
  populateRequest.outputSource.PublishPlannedInput(Populator.ReadQueuedInputSource(populateRequest));
  const auto requested_at = request.requestedAt;
  const auto scheduled_at = std::chrono::steady_clock::now();
  const int priority = request.priority;
  const uint64_t request_id = request.requestId;
  const uint64_t demand_id = request.demandId;
  const int max_height = request.settings->value.MaxHeight;
  const std::size_t request_queue_live_at_schedule =
      QueuedRequests.empty() ? 0 : QueuedRequests.size() - 1;
  const std::size_t request_queue_heap_at_schedule = Queue.size();
  const std::size_t worker_pending_at_submit = Pool.GetPendingJobCount();
  const std::size_t worker_active_at_submit = Pool.GetActiveJobCount();
  const std::size_t worker_count = Pool.GetWorkerCount();
  auto worker =
      [this, worker_input = std::move(worker_input),
       retry_request=request, buffer_budget=BufferBudget, control_memory=ControlMemory,
       requested_at, scheduled_at, priority,
       request_id, demand_id,
       max_height, request_queue_live_at_schedule,
       request_queue_heap_at_schedule, worker_pending_at_submit,
       worker_active_at_submit, worker_count,
       generation_start_cap_per_frame, result_slot]() mutable
      {
        // Populate and its pins/borrowed views end before this guard. Retire
        // convenience roots while the callable still owns its work credit;
        // the pool publishes idle only after releasing the callable itself.
        UCatalogThreadReadsScope catalog_reads;
        auto &populateRequest=worker_input.value;
        PendingResult pending;
        pending.resultSlot = result_slot;
        pending.requestId = request_id;
        pending.demandId = demand_id;
        pending.priority = priority;
        pending.maxHeight = max_height;
        pending.requestedAt = requested_at;
        pending.scheduledAt = scheduled_at;
        pending.generationStartedAt = std::chrono::steady_clock::now();
        const auto generation_started = pending.generationStartedAt;
        pending.requestQueueLiveAtSchedule =
            request_queue_live_at_schedule;
        pending.requestQueueHeapAtSchedule =
            request_queue_heap_at_schedule;
        pending.workerPendingAtSubmit = worker_pending_at_submit;
        pending.workerActiveAtSubmit = worker_active_at_submit;
        pending.workerCount = worker_count;
        pending.generationStartCapPerFrame =
            generation_start_cap_per_frame;
        try {
          UBufferBudgetScope budget_scope({buffer_budget,std::allocate_shared<BufferBudgetJob>(
              USharedCountingAllocator<BufferBudgetJob>{control_memory})},
              {&control_memory,&worker_input.owner,BufferJobSourceProfile::Counted,true});
          if (buffer_budget->TracksLiveRequests() &&
              !(PopulationWorkingStorageWitnesses.load(std::memory_order_relaxed) &
                GenerationWorkingStorageObserver::ReadyOverlap))
          {
            GenerationWorkingStorageObserver observer(*this, *buffer_budget);
            {
              PopulationAllocatorObserverScope observing(&observer);
              pending.result = Populator.Populate(populateRequest);
            }
            if (pending.result.token.IsValidFor(populateRequest.chunkCoord, populateRequest.token.sequence) &&
                pending.result.coord == populateRequest.chunkCoord && !populateRequest.shouldCancel())
              observer.Report(pending.result, request_id, PopulationWorkingStorageWitnesses);
          }
          else
          {
            pending.result = Populator.Populate(populateRequest);
          }
        } catch(const UBufferBudgetExceeded &) {
          pending.result.coord=populateRequest.chunkCoord;
          pending.result.token=populateRequest.token;
          pending.retryBuffer = true;
          BufferSerialMode.store(true,std::memory_order_relaxed);
        } catch(const std::bad_alloc &) {
          // Keep the same immutable input for a later ordinary Tick. The
          // completed ring is preallocated for every retained-result lease.
          pending.result.coord=populateRequest.chunkCoord;
          pending.result.token=populateRequest.token;
          pending.retryBuffer = true;
          BufferSerialMode.store(true,std::memory_order_relaxed);
        }
        if (!pending.result.discarded && !populateRequest.shouldCancel())
          pending.request = std::move(retry_request);
        pending.generationFinishedAt = std::chrono::steady_clock::now();
        pending.generationMs = std::chrono::duration<double, std::milli>(
                                   pending.generationFinishedAt -
                                   generation_started)
                                   .count();
        try { LogProceduralRequest(
            "worker_finished", pending.result.coord, pending.requestId,
            pending.demandId,
            "discarded=" + std::to_string(pending.result.discarded ? 1 : 0) +
                " generation_ms=" + std::to_string(pending.generationMs));
        } catch(const std::bad_alloc &) {} // diagnostics cannot discard the retry/result
        if(!pending.result.buffer.GetOwnedAllocationBytes())
          result_slot->source->ReturnedNoStorage(result_slot->ticket);
        else result_slot->source->Publish(result_slot->ticket,pending.result.buffer.GetGenerationColumnWriteSource(),true);
        Completed.Push(std::move(pending));
      };
  // Keep the full callable and its shared control block in tracked storage.
  // std::function receives only a small shared-owner dispatch wrapper.
  auto task=std::allocate_shared<decltype(worker)>(
      USharedCountingAllocator<decltype(worker)>{ControlMemory},std::move(worker));
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  static_assert(!std::_Is_large<std::_Func_impl_no_alloc<GenerationDispatch, void>>);
#endif
  if (!Pool.TryEnqueue(GenerationDispatch{this, std::move(work_slot), std::move(task)})) return false;
  States[request.coord].state = ChunkLoadState::Generating;
  // The task is already enqueued. Diagnostic allocation cannot roll back
  // ownership or turn successful submission into a second queued request.
  try { LogProceduralRequest(
      "worker_submitted", request.coord, request.requestId,
      request.demandId, "priority=" + std::to_string(request.priority));
  } catch(const std::bad_alloc &) {}
  return true;
}

bool UChunkLoadScheduler::HasResultCapacity() const
{
  const auto retained = GetRetainedGenerationResultCount();
  return retained < kMaxRetainedGenerationResults &&
         (!BufferSerialMode.load(std::memory_order_relaxed) || retained == 0) &&
         BufferBudget->UsedBytes() < BufferBudget->LimitBytes();
}

bool UChunkLoadScheduler::CanStartWithFullTerrain(const PendingRequest &request,
                                                  const UChunkManager &chunks,
                                                  const RequiredDataLease *entryReserve)
{
  return (entryReserve && entryReserve->Contains(request.coord)) ||
         (chunks.HasResidentTerrainColumn(request.coord) &&
          (!request.blockedColumn || chunks.HasResidentTerrainColumn(*request.blockedColumn)));
}

bool UChunkLoadScheduler::RequeueResult(const PendingResult &pending,
                                       std::optional<glm::ivec3> blockedColumn)
{
  auto retry = pending.request;
  const auto priority = RequestPriorities.find(retry.coord);
  if (priority != RequestPriorities.end())
    retry.priority = priority->second;
  retry.queueRevision = NextRequestQueueRevision++;
  retry.blockedColumn = blockedColumn;
  try
  {
    const auto [entry, inserted] = QueuedRequests.try_emplace(retry.coord, retry);
    if (!inserted)
      return false;
    try
    {
      Queue.insert(std::move(retry));
    }
    catch (...)
    {
      QueuedRequests.erase(entry);
      throw;
    }
    States.find(entry->first)->second.state = ChunkLoadState::Requested;
    return true;
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
}

void UChunkLoadScheduler::Tick(UBlockWorld &world, int maxCommitsPerFrame,
                               int maxGenerationStartsPerFrame,
                               double maxApplyMsPerFrame,
                               bool allowBoundedReadyDrain,
                               std::optional<std::size_t> terrainLimit,
                               const RequiredDataLease *entryReserve,
                               TerrainIngressState *terrainIngress)
{
  LastTickApplyMs = 0.0;
  LastCommitsThisFrame = 0;
  const auto &chunks = world.GetChunkManager();
  const auto terrain_full = [&] {
    return terrainLimit && chunks.GetResidentTerrainColumnCount() >= *terrainLimit;
  };
  StartQueuedGenerationWorkers(maxGenerationStartsPerFrame, terrain_full() ? &chunks : nullptr,
                               entryReserve);

  std::vector<PendingResult> ready = Completed.DrainAll();
  TickBatchStorage.count=ready.size();
  TickBatchStorage.capacity_bytes=ready.capacity()*sizeof(PendingResult);
  TickBatchStorage.peak_capacity_bytes=std::max(TickBatchStorage.peak_capacity_bytes,
      TickBatchStorage.capacity_bytes);
  // During intentional movement, use the actual drained batch rather than a
  // racy queue snapshot taken by WorldStreaming before Tick. Bound both the
  // result count and synchronous ApplyTo + MarkDirty time; one commit may
  // exceed the target.
  if (allowBoundedReadyDrain && ready.size() > 1)
  {
    constexpr int kReadyDrainMaxCommitsPerFrame = 3;
    constexpr double kReadyDrainApplyBudgetMs = 12.0;
    maxCommitsPerFrame = std::max(
        maxCommitsPerFrame,
        std::min(kReadyDrainMaxCommitsPerFrame,
                 static_cast<int>(ready.size())));
    maxApplyMsPerFrame = std::max(maxApplyMsPerFrame,
                                  kReadyDrainApplyBudgetMs);
  }
  std::sort(ready.begin(), ready.end(),
            [this](const PendingResult &a, const PendingResult &b)
            {
              auto live_priority = [this](const PendingResult &pending) -> int
              {
                const auto it = RequestPriorities.find(pending.result.coord);
                if (it != RequestPriorities.end())
                {
                  return it->second;
                }
                return pending.priority;
              };
              return live_priority(a) < live_priority(b);
            });
  const bool needs_result_slot = terrain_full() && !HasResultCapacity() &&
      ready.size() == GetRetainedGenerationResultCount() &&
      std::any_of(Queue.begin(), Queue.end(), [&](const PendingRequest &request) {
        return CanStartWithFullTerrain(request, chunks, entryReserve);
      });
  PendingResult *held_result = nullptr;
  std::optional<glm::ivec3> held_column;
  int committed = 0;
  for (PendingResult &pending : ready)
  {
    const auto tokenIt = ActiveTokens.find(pending.result.coord);
    if (tokenIt == ActiveTokens.end() ||
        !pending.result.token.IsValidFor(pending.result.coord,
                                         tokenIt->second.sequence))
    {
      // A stale worker must not erase or overwrite state for a newer request
      // at the same coordinate.
      LogProceduralRequest(
          "stale_worker_result", pending.result.coord, pending.requestId,
          pending.demandId, "stage=apply");
      continue;
    }
    // ActiveTokens records this scheduler's submission, not the current
    // cross-owner authority. Disk loading or another owner may advance the
    // registry after generation finished and before this ready buffer applies.
    if (!pending.result.token.IsValidFor(
            pending.result.coord, Tokens.Current(pending.result.coord).sequence))
    {
      LogProceduralRequest("stale_worker_result", pending.result.coord,
                           pending.requestId, pending.demandId,
                           "stage=apply_registry");
      // The preceding identity check proved this is still our exact old
      // submission. Retire its metadata without bumping the newer registry
      // token or interfering with another owner's terrain.
      States.erase(pending.result.coord);
      ActiveTokens.erase(tokenIt);
      ActiveRequestIds.erase(pending.result.coord);
      RequestPriorities.erase(pending.result.coord);
      InitialRequestPriorities.erase(pending.result.coord);
      RequestPriorityRefreshCounts.erase(pending.result.coord);
      const auto queued = QueuedRequests.find(pending.result.coord);
      if (queued != QueuedRequests.end() &&
          queued->second.token.sequence == pending.result.token.sequence)
        EraseQueuedRequest(pending.result.coord);
      continue;
    }
    if (pending.retryBuffer)
    {
      if (!RequeueResult(pending, pending.request.blockedColumn))
        Completed.Push(std::move(pending));
      continue;
    }
    if (pending.result.discarded)
    {
      LogProceduralRequest(
          "discarded", pending.result.coord, pending.requestId,
          pending.demandId, "stage=apply");
      Tokens.Retire(pending.result.coord,pending.result.token.sequence);
      States.erase(pending.result.coord);
      ActiveTokens.erase(tokenIt);
      ActiveRequestIds.erase(pending.result.coord);
      RequestPriorities.erase(pending.result.coord);
      InitialRequestPriorities.erase(pending.result.coord);
      RequestPriorityRefreshCounts.erase(pending.result.coord);
      continue;
    }
    States[pending.result.coord].state = ChunkLoadState::Ready;
    const bool apply_budget_exhausted =
        committed > 0 && maxApplyMsPerFrame > 0.0 &&
        LastTickApplyMs >= maxApplyMsPerFrame;
    if (committed >= maxCommitsPerFrame || apply_budget_exhausted)
    {
      Completed.Push(std::move(pending));
      continue;
    }
    // Apply whole generation results. A single result starting below the
    // threshold can cross it. At capacity a required entry source may still
    // apply its whole footprint, including its cross-column feature writes.
    if (terrain_full() && !(entryReserve && entryReserve->Contains(pending.result.coord)))
    {
      if (auto new_column = pending.result.buffer.FindNewTerrainColumn(chunks))
      {
        if (needs_result_slot)
        {
          // The batch is ranked. Retain the last blocked result as the one
          // candidate for making space for a resident request.
          if (held_result)
            Completed.Push(std::move(*held_result));
          held_result = &pending;
          held_column = new_column;
        }
        else
          Completed.Push(std::move(pending));
        continue;
      }
    }
    const double ready_wait_ms = std::chrono::duration<double, std::milli>(
                                     std::chrono::steady_clock::now() -
                                     pending.generationFinishedAt)
                                     .count();
    const auto livePriorityIt = RequestPriorities.find(pending.result.coord);
    const int priorityAtCommit =
        livePriorityIt != RequestPriorities.end() ? livePriorityIt->second
                                                   : pending.priority;
    const auto initialPriorityIt =
        InitialRequestPriorities.find(pending.result.coord);
    const int initialPriority =
        initialPriorityIt != InitialRequestPriorities.end()
            ? initialPriorityIt->second
            : pending.priority;
    const auto priorityRefreshIt =
        RequestPriorityRefreshCounts.find(pending.result.coord);
    const uint64_t priorityRefreshCount =
        priorityRefreshIt != RequestPriorityRefreshCounts.end()
            ? priorityRefreshIt->second
            : 0;
    const auto apply_t0 = std::chrono::high_resolution_clock::now();
    if(terrainIngress)terrainIngress->Publish(chunks,pending.result.buffer.GetGenerationColumnWriteSource()); // Actual generation ingress preinstall source.
    try
    {
      const bool declared=terrainIngress&&terrainIngress->Read(chunks).Complete()&&pending.resultSlot&&
        pending.resultSlot->source==GenerationSources&&pending.result.buffer.IsGenerationColumnSourceBoundTo(
            ResultSources,pending.resultSlot->ticket,pending.result.coord);
      const auto producer=world.GetChunkManager().BeginTerrainProducerInput(
          declared?TerrainCreationProducerKind::Scheduler:TerrainCreationProducerKind::Unsupported,
          declared?std::optional<uint64_t>{pending.result.buffer.GetGenerationColumnWriteSource().columns_upper}:std::nullopt);
      pending.result.buffer.ApplyTo(world);
    }
    catch(...)
    {
      // These values still own their original physical result credits. The
      // preallocated completed ring covers every credit, including workers
      // finishing while this batch is borrowed. Preserve the exact outputs.
      if(held_result)Completed.Push(std::move(*held_result));
      for(auto *retry=&pending;retry!=ready.data()+ready.size();++retry)
        if(retry->resultSlot)Completed.Push(std::move(*retry));
      throw;
    }
    States[pending.result.coord].state = ChunkLoadState::Committed;
    ActiveTokens.erase(pending.result.coord);
    ActiveRequestIds.erase(pending.result.coord);
    RequestPriorities.erase(pending.result.coord);
    InitialRequestPriorities.erase(pending.result.coord);
    RequestPriorityRefreshCounts.erase(pending.result.coord);
    int min_y = 0;
    int max_y = pending.maxHeight;
    if (pending.result.buffer.HasYBounds())
    {
      min_y = pending.result.buffer.GetMinY();
      max_y = pending.result.buffer.GetMaxY();
    }
    if (MarkDirty)
    {
      MarkDirty(pending.result.coord, min_y, max_y,
                pending.result.fluidSealed);
    }
    // Include MarkDirty in apply wall — previously invisible in stream_ms gap.
    const double apply_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::high_resolution_clock::now() -
                                apply_t0)
                                .count();
    LastTickApplyMs += apply_ms;
    if (IsWorldColumnSourceTraceEnabled())
    {
      const double queue_ms = std::chrono::duration<double, std::milli>(
                                  pending.generationStartedAt -
                                  pending.requestedAt)
                                  .count();
      const double scheduler_queue_ms = std::chrono::duration<double, std::milli>(
                                            pending.scheduledAt -
                                            pending.requestedAt)
                                            .count();
      const double worker_pool_queue_ms = std::chrono::duration<double, std::milli>(
                                              pending.generationStartedAt -
                                              pending.scheduledAt)
                                              .count();
      const double total_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() -
                                  pending.requestedAt)
                                  .count();
      const std::string message =
          "source=procedural outcome=committed coord=(" +
          std::to_string(pending.result.coord.x) + ",0," +
          std::to_string(pending.result.coord.z) + ") request_id=" +
          std::to_string(pending.requestId) + " demand_id=" +
          std::to_string(pending.demandId) + " priority=" +
          std::to_string(pending.priority) + " token=" +
          std::to_string(pending.result.token.sequence) + " queue_ms=" +
          std::to_string(queue_ms) + " scheduler_queue_ms=" +
          std::to_string(scheduler_queue_ms) + " worker_pool_queue_ms=" +
          std::to_string(worker_pool_queue_ms) +
          " request_queue_live_at_schedule=" +
          std::to_string(pending.requestQueueLiveAtSchedule) +
          " request_queue_heap_at_schedule=" +
          std::to_string(pending.requestQueueHeapAtSchedule) +
          " worker_pending_at_submit=" +
          std::to_string(pending.workerPendingAtSubmit) +
          " worker_active_at_submit=" +
          std::to_string(pending.workerActiveAtSubmit) +
          " worker_count=" + std::to_string(pending.workerCount) +
          " generation_start_cap_per_frame=" +
          std::to_string(pending.generationStartCapPerFrame) +
          " generation_ms=" +
          std::to_string(pending.generationMs) + " ready_wait_ms=" +
          std::to_string(ready_wait_ms) + " priority_initial=" +
          std::to_string(initialPriority) + " priority_at_schedule=" +
          std::to_string(pending.priority) + " priority_at_commit=" +
          std::to_string(priorityAtCommit) + " priority_refresh_n=" +
          std::to_string(priorityRefreshCount) + " ready_batch_n=" +
          std::to_string(ready.size()) + " max_commits_per_frame=" +
          std::to_string(maxCommitsPerFrame) + " max_apply_budget_ms=" +
          std::to_string(maxApplyMsPerFrame) + " apply_ms=" +
          std::to_string(apply_ms) + " total_ms=" + std::to_string(total_ms);
      CubatariumLogInfo("WorldColumnSource", message);
    }
    ++committed;
  }
  if (held_result)
  {
    const bool another_slot_released = std::any_of(ready.begin(), ready.end(), [&](const auto &result) {
      return &result != held_result && result.resultSlot;
    });
    if (another_slot_released || !RequeueResult(*held_result, held_column))
      Completed.Push(std::move(*held_result));
  }
  LastCommitsThisFrame = committed;
}

int UChunkLoadScheduler::StartQueuedGenerationWorkers(int maxStarts,
                                                      const UChunkManager *fullTerrain,
                                                      const RequiredDataLease *entryReserve)
{
  if(Queue.empty() && GetRetainedGenerationResultCount()==0 && BufferBudget->UsedBytes()==0)
    BufferSerialMode.store(false,std::memory_order_relaxed);
  int generationStarts = 0;
  while (!Queue.empty() && generationStarts < maxStarts)
  {
    auto next_it = Queue.begin();
    if (fullTerrain)
    {
      next_it = std::find_if(next_it, Queue.end(), [&](const PendingRequest &request) {
        return CanStartWithFullTerrain(request, *fullTerrain, entryReserve);
      });
      if (next_it == Queue.end())
        break;
    }
    // Retain the existing node so a refused construction can restore rank and
    // ownership without allocating while memory is still unavailable.
    auto next_node = Queue.extract(next_it);
    const PendingRequest &next = next_node.value();
    const auto stateIt = States.find(next.coord);
    const auto queuedIt = QueuedRequests.find(next.coord);
    if (stateIt == States.end() ||
        stateIt->second.state != ChunkLoadState::Requested ||
        queuedIt == QueuedRequests.end() ||
        queuedIt->second.queueRevision != next.queueRevision)
    {
      continue;
    }
    const auto priorityIt = RequestPriorities.find(next.coord);
    if (priorityIt != RequestPriorities.end() &&
        next.priority != priorityIt->second)
    {
      continue;
    }
    try {
      if (!ScheduleWorker(next, maxStarts)) {
        Queue.insert(std::move(next_node));
        break;
      }
    } catch(const std::bad_alloc &) {
      Queue.insert(std::move(next_node));
      break;
    } catch(...) {
      Queue.insert(std::move(next_node));
      throw;
    }
    QueuedRequests.erase(queuedIt);
    ++generationStarts;
  }
  return generationStarts;
}

int UChunkLoadScheduler::GetAvailableGenerationWorkerSlots() const
{
  const JobThreadPoolSnapshot snapshot = Pool.GetSnapshot();
  const std::size_t occupied = snapshot.pending + snapshot.active;
  if (!HasResultCapacity())
    return 0;
  const size_t retained = GetRetainedGenerationResultCount();
  return static_cast<int>(std::min(
      snapshot.workers > occupied ? snapshot.workers - occupied : size_t{0},
      retained < kMaxRetainedGenerationResults ? kMaxRetainedGenerationResults-retained : size_t{0}));
}

UChunkLoadScheduler::MetadataStorageSnapshot UChunkLoadScheduler::GetMetadataStorageSnapshot() const
{
  MetadataStorageSnapshot snapshot{MetadataMemory.GetSnapshot(),0};
  // The ordered index shares each authoritative request's immutable settings.
  for(const auto &entry:QueuedRequests)
    snapshot.pending_string_capacity_bytes+=SettingsStringCapacity(entry.second.settings->value);
  return snapshot;
}

size_t UChunkLoadScheduler::RetireCommittedOutsideInterest(glm::ivec3 center,int radius,
    const std::function<bool(glm::ivec3)> &has_owner,size_t budget)
{
  const size_t count=std::min({budget,size_t{32},States.size()});
  if(count==0) return 0;
  auto it=MetadataRetirementCursor ? States.upper_bound(*MetadataRetirementCursor) : States.begin();
  if(it==States.end()) it=States.begin();
  std::vector<glm::ivec3> keys; keys.reserve(count);
  for(size_t n=0;n<count;++n) {
    keys.push_back(it->first); MetadataRetirementCursor=it->first;
    if(++it==States.end()) it=States.begin();
  }
  size_t retired=0;
  for(const auto key:keys) {
    const auto state=States.find(key);
    if(state==States.end() || state->second.state!=ChunkLoadState::Committed) continue;
    const int64_t distance=std::max(std::abs(int64_t(key.x)-center.x),std::abs(int64_t(key.z)-center.z));
    if(distance<=std::max(0,radius) || (has_owner && has_owner(key))) continue;
    Cancel(key,"abandoned_interest"); ++retired;
  }
  return retired;
}

bool UChunkLoadScheduler::IsCommitted(glm::ivec3 coord) const
{
  const auto it = States.find(coord);
  return it != States.end() && it->second.state == ChunkLoadState::Committed;
}

bool UChunkLoadScheduler::IsPending(glm::ivec3 coord) const
{
  const auto it = States.find(coord);
  if (it == States.end())
  {
    return false;
  }
  return it->second.state != ChunkLoadState::Absent &&
         it->second.state != ChunkLoadState::Committed;
}

ChunkLoadState UChunkLoadScheduler::GetState(glm::ivec3 coord) const
{
  const auto it = States.find(coord);
  if (it == States.end())
  {
    return ChunkLoadState::Absent;
  }
  return it->second.state;
}

int UChunkLoadScheduler::GetPendingQueueCount() const
{
  return static_cast<int>(Queue.size());
}

int UChunkLoadScheduler::GetGenInFlightCount() const
{
  return static_cast<int>(Pool.GetActiveJobCount());
}

int UChunkLoadScheduler::GetCompletedReadyCount() const
{
  return static_cast<int>(Completed.Size());
}

size_t UChunkLoadScheduler::GetCompletedReadyPayloadBytes() const
{
  return InspectReadyStorage().backing.requested;
}

UChunkLoadScheduler::GenerationOwnerSource UChunkLoadScheduler::GetGenerationOwnerSourceSnapshot() const
{
  GenerationOwnerSource out;out.owner=this;
  out.request_capacity=kMaxActiveGenerationRequests;out.covered|=1;
  out.state_capacity=MetadataCapacity;out.covered|=2; // Actual configured generation state-capacity source.
  out.result_capacity=kMaxRetainedGenerationResults;out.covered|=4;
  out.queued=Queue.size();out.queue_index=QueuedRequests.size();out.active=ActiveTokens.size();out.states=States.size();out.covered|=8;
  out.retained=GetRetainedGenerationResultCount();out.covered|=16;
  out.ready=Completed.Size();out.covered|=32;
  out.source=GenerationSources->Read();out.covered|=64;
  return out;
}

UChunkLoadScheduler::ReadyStorageSnapshot UChunkLoadScheduler::InspectReadyStorage() const
{
  ReadyStorageSnapshot out;
  StlSourceStorage slots;
  Completed.InspectStorage(
      [&](size_t capacity) {
        out.capacity = capacity;
        slots.Buffer(capacity, sizeof(PendingResult));
        // Queue ownership is stable while the backing total is sampled.
        // Ready payloads from another budget stay outside this subset.
        if (BufferBudget->TracksLiveRequests())
          out.live_budget_backing = BufferBudget->LiveRequestedBytes();
      }, [&](const PendingResult &pending) {
        ++out.ready;
        const auto &buffer = pending.result.buffer;
        const size_t bytes = buffer.GetOwnedAllocationBytes();
        NameStorageAdd(out.backing, bytes);
        if (out.live_budget_backing && buffer.OwnsStorageIn(*BufferBudget))
          NameStorageAdd(out.ready_budget_backing, bytes);
      });
  out.slots = slots.bytes;
  return out;
}

int UChunkLoadScheduler::GetGenBacklogTotal() const
{
  return GetPendingQueueCount() + GetGenInFlightCount() + GetCompletedReadyCount();
}

} // namespace cutum
