#pragma once

#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/AllocationCountingResource.h"
#include "Core/Memory/SharedCountingAllocator.h"
#include "Core/Memory/NameStorageSource.h"
#include "World/Chunks/ChunkBuffer.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include <chrono>
#include <atomic>
#include <memory>
#include <cstdint>
#include <functional>
#include <set>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UBlockWorld;
class UChunkMeshCache;
class UCore;
struct RequiredDataLease;
class TerrainIngressState;

enum class ChunkLoadState
{
  Absent,
  Requested,
  Generating,
  Ready,
  Committed
};

class UChunkLoadScheduler
{
  friend class UWorldStreaming;
public:
  template<class Inspector> void InspectJobPools(Inspector &out) const
  {out.Pool("stream-generation",Pool,4);}
  static constexpr size_t kMaxRetainedGenerationResults = 8;
  struct DispatchStorage
  {
    size_t workers{}, pending{}, active{}, retained{}, queueBytes{}, inlineSize{};
  };
  std::optional<DispatchStorage> InspectDispatchStorage() const;
  static constexpr size_t kMaxActiveGenerationRequests = 1024;
  static constexpr size_t kSettingsPayloadBudget = 16*1024*1024;
  size_t SettingsPayloadBytes() const { return SettingsBudget->used.load(std::memory_order_relaxed); }
  size_t SettingsPayloadPeak() const { return SettingsBudget->peak.load(std::memory_order_relaxed); }
  size_t SettingsPayloadLimit() const { return std::max(kSettingsPayloadBudget,SettingsBudget->largest_single); }
  static constexpr size_t kBufferByteBudget=128*1024*1024;
  size_t BufferReservedBytes() const { return BufferBudget->UsedBytes(); }
  size_t BufferReservedPeak() const { return BufferBudget->PeakBytes(); }
  size_t BufferBudgetLimit() const { return BufferBudget->LimitBytes(); }
  UAllocationCountingResource::Snapshot GetControlAllocationSnapshot() const
  { return ControlMemory->GetSnapshot(); }
  struct TickBatchStorageSnapshot { size_t count{0},capacity_bytes{0},peak_capacity_bytes{0}; };
  TickBatchStorageSnapshot GetTickBatchStorageSnapshot() const { return TickBatchStorage; }
  uint64_t CapacityRefusedCount() const { return CapacityRefused; }
  void SetMetadataCapacity(size_t capacity) { MetadataCapacity=capacity; }
  size_t MetadataCount() const { return States.size(); }
  struct MetadataStorageSnapshot
  {
    UAllocationCountingResource::Snapshot containers;
    // Character capacity outside inline strings; allocator/OS overhead excluded.
    size_t pending_string_capacity_bytes{0};
  };
  // Owner-thread diagnostic scan, not part of per-frame maintenance.
  MetadataStorageSnapshot GetMetadataStorageSnapshot() const;
  size_t RetireCommittedOutsideInterest(glm::ivec3 center,int radius,
      const std::function<bool(glm::ivec3)> &has_owner,size_t budget=32);
  size_t GetRetainedGenerationResultCount() const
  { return RetainedResults->load(std::memory_order_relaxed); }
  struct GenerationOwnerSource
  {
    const void *owner{};size_t request_capacity{},state_capacity{},result_capacity{},queued{},queue_index{},active{},states{},retained{},ready{};
    GenerationColumnSourceBank::Summary source;uint32_t covered{};
    bool CountsComplete() const
    {return owner&&covered==127&&queued==queue_index&&queued<=active&&active<=request_capacity&&states<=state_capacity&&
      retained<=result_capacity&&ready<=retained&&source.leased<=result_capacity&&!source.overflow;}
    bool OutputSourcesComplete() const
    {
      // Counter reservation precedes bank acquisition/work; bank release
      // follows payload destruction and precedes counter release. A gap owns
      // no output,unlike a live Unknown slot,which always rejects qualification.
      return CountsComplete()&&source.leased<=retained&&!source.unknown;
    }
    // Future writes from already retained physical results require every
    // reservation to have a declared footprint (or an explicit empty result).
    // A queued Preparing job and the reservation-before-bank gap are not zero.
    // This does not bound unscheduled requests or replace their input domain.
    std::optional<uint64_t> DeclaredOutputColumnsUpper() const noexcept
    {
      if(!OutputSourcesComplete()||source.preparing||source.leased!=retained||
         source.empty>source.leased||source.known!=source.leased-source.empty)return std::nullopt;
      return source.columns_sum;
    }
    // IsPending only accepts keys in States. This source is its configured
    // producer ceiling,not the current state count or active-request cap.
    std::optional<size_t> PendingColumnsUpper() const noexcept
    {return CountsComplete()?std::optional<size_t>{state_capacity}:std::nullopt;}
  };
  GenerationOwnerSource GetGenerationOwnerSourceSnapshot() const;
  GenerationColumnSourceBank::AdmittedSummary GetAdmittedGenerationOutputSourceSnapshot() const
  {
    const auto environment=Populator.ReadQueuedInputEnvironment();
    auto out=GenerationSources->ReadAdmitted(environment);
    const auto counts=GetGenerationOwnerSourceSnapshot();
    out.known=out.known&&counts.CountsComplete()&&counts.retained==out.leased&&counts.source.revision==out.revision&&
        environment.Same(Populator.ReadQueuedInputEnvironment());
    return out;
  }
  bool IsAdmittedGenerationOutputSourceCurrent(const GenerationColumnSourceBank::AdmittedSummary &source) const
  {return source.ColumnsUpper()&&source.Same(GetAdmittedGenerationOutputSourceSnapshot());}
  using MarkChunkDirtyFn =
      std::function<void(glm::ivec3 coord, int minY, int maxY,
                         bool fluidSealed)>;
  using ColumnMeshDirtyFn =
      std::function<void(glm::ivec3 groundCoord, int minY, int maxY)>;

  UChunkLoadScheduler(IUChunkPopulator &populator,
                      UChunkGenerationRegistry &tokens, bool trackBufferRequests = false);

  void SetMarkDirtyFn(MarkChunkDirtyFn fn);
  void SetColumnMeshDirtyFn(ColumnMeshDirtyFn fn);
  // False transfers no ownership; caller retains/revisits required-data demand.
  bool RequestLoad(glm::ivec3 coord, int priority,
                   const ProceduralSettings &settings,
                   glm::ivec2 column_origin = glm::ivec2(0),
                   bool has_column_origin = false,
                   uint64_t demand_id = 0);
  int CancelPendingOutsideRadius(glm::ivec3 center, int radius_chunks);
  void Cancel(glm::ivec3 coord, const char *reason = "cancelled");
  void CancelAllPending(std::chrono::milliseconds worker_wait =
                            std::chrono::milliseconds(2000),
                        const char *reason = "cancelled_all");
  bool WaitForWorkersIdle(std::chrono::milliseconds timeout =
                               std::chrono::milliseconds(10000));
  /// Cancel + short wait, then detach leftover workers for process exit.
  void ShutdownForProcessExit(std::chrono::milliseconds timeout =
                                  std::chrono::milliseconds(250));
  void Invalidate(glm::ivec3 coord);
  void Tick(UBlockWorld &world, int maxCommitsPerFrame,
            int maxGenerationStartsPerFrame = 4,
            double maxApplyMsPerFrame = 0.0,
            bool allowBoundedReadyDrain = false,
            std::optional<std::size_t> terrainLimit = std::nullopt,
            const RequiredDataLease *entryReserve = nullptr,
            TerrainIngressState *terrainIngress = nullptr);
  /// Admit already-requested generation work without applying completed
  /// results. Used by bounded fallback paths that cannot run a full Tick.
  int StartQueuedGenerationWorkers(int maxStarts,
                                   const UChunkManager *fullTerrain = nullptr,
                                   const RequiredDataLease *entryReserve = nullptr);
  int GetAvailableGenerationWorkerSlots() const;
  bool IsCommitted(glm::ivec3 coord) const;
  bool IsPending(glm::ivec3 coord) const;
  ChunkLoadState GetState(glm::ivec3 coord) const;
  int GetPendingQueueCount() const;
  int GetGenInFlightCount() const;
  int GetCompletedReadyCount() const;
  size_t GetCompletedReadyPayloadBytes() const;
  struct ReadyStorageSnapshot
  {
    NameStorageEnvelope slots{0, true, false}, backing{0, true, false};
    size_t ready{}, capacity{};
    std::optional<size_t> live_budget_backing;
    NameStorageEnvelope ready_budget_backing{0, true, false};
  };
  ReadyStorageSnapshot InspectReadyStorage() const;
  int GetGenBacklogTotal() const;
  double GetLastTickApplyMs() const { return LastTickApplyMs; }
  /// Era25: gen commits applied during last Tick (frame honesty).
  int GetLastCommitsThisFrame() const { return LastCommitsThisFrame; }

private:
  friend class AllocatorOwnerCensus;
  friend struct AllocatorReturnedControlsProbe;
  friend struct GenerationProducerRetirementProbe;
  friend struct StreamingSchedulerReinitProbe;
  friend struct CatalogWorkerRetirementProbe;
  friend struct GenerationSchedulerSourceProbe;
  friend void RunTerrainSaveFailureProbe(UCore &core);
  struct SettingsBudgetState
  {
    std::atomic<size_t> used{0},peak{0};
    std::atomic<size_t> snapshots_created{0};
    size_t largest_single{0}; // owner thread; no worker writes this limit
  };
  struct SettingsReservation
  {
    std::shared_ptr<SettingsBudgetState> budget;
    size_t charge{0};
    SettingsReservation(std::shared_ptr<SettingsBudgetState> owner, size_t bytes)
        : budget(std::move(owner)), charge(bytes) {}
    SettingsReservation(SettingsReservation &&other) noexcept
        : budget(std::move(other.budget)), charge(other.charge) {}
    SettingsReservation(const SettingsReservation &) = delete;
    ~SettingsReservation() { if(budget) budget->used.fetch_sub(charge,std::memory_order_relaxed); }
  };
  struct OwnedSettings
  {
    // Reverse member destruction frees text before publishing available credit.
    SettingsReservation reservation;
    ProceduralSettings value;
    OwnedSettings(const ProceduralSettings &source, SettingsReservation credit)
        : reservation(std::move(credit)), value(source)
    { reservation.budget->snapshots_created.fetch_add(1,std::memory_order_relaxed); }
  };
  struct PendingRequest
  {
    glm::ivec3 coord;
    uint64_t requestId{0};
    uint64_t demandId{0};
    int priority{0};
    ChunkGenerationToken token;
    std::chrono::steady_clock::time_point requestedAt{};
    uint64_t queueRevision{0};
    std::shared_ptr<const OwnedSettings> settings;
    glm::ivec2 columnOrigin{0};
    bool hasColumnOrigin{false};
    std::optional<glm::ivec3> blockedColumn;
  };

  struct ResultSlotGuard
  {
    std::shared_ptr<std::atomic<size_t>> count;
    std::shared_ptr<GenerationColumnSourceBank> source;
    GenerationColumnSourceBank::Ticket ticket;
    ~ResultSlotGuard() {if(source)source->Release(ticket);if(count)count->fetch_sub(1,std::memory_order_relaxed);}
  };
  struct PendingResult
  {
    std::shared_ptr<ResultSlotGuard> resultSlot;
    ChunkPopulateResult result;
    PendingRequest request{};
    bool retryBuffer{false};
    uint64_t requestId{0};
    uint64_t demandId{0};
    int priority{0};
    int maxHeight{256};
    std::chrono::steady_clock::time_point requestedAt{};
    std::chrono::steady_clock::time_point scheduledAt{};
    std::chrono::steady_clock::time_point generationStartedAt{};
    std::chrono::steady_clock::time_point generationFinishedAt{};
    double generationMs{0.0};
    std::size_t requestQueueLiveAtSchedule{0};
    std::size_t requestQueueHeapAtSchedule{0};
    std::size_t workerPendingAtSubmit{0};
    std::size_t workerActiveAtSubmit{0};
    std::size_t workerCount{0};
    int generationStartCapPerFrame{0};
  };

  struct RequestCompare
  {
    bool operator()(const PendingRequest &a, const PendingRequest &b) const
    {
      if (a.priority != b.priority) return a.priority < b.priority;
      if (a.requestedAt != b.requestedAt) return a.requestedAt < b.requestedAt;
      return a.queueRevision < b.queueRevision;
    }
  };

  bool ScheduleWorker(const PendingRequest &request,
                      int generation_start_cap_per_frame);
  bool HasResultCapacity() const;
  static bool CanStartWithFullTerrain(const PendingRequest &request,
                                      const UChunkManager &chunks,
                                      const RequiredDataLease *entryReserve);
  bool RequeueResult(const PendingResult &pending,
                     std::optional<glm::ivec3> blockedColumn);
  void EraseQueuedRequest(glm::ivec3 coord);

  struct StateRecord
  {
    ChunkLoadState state{ChunkLoadState::Absent};
    uint64_t sequence{0};
  };
  struct CoordinateLess
  {
    bool operator()(glm::ivec3 a,glm::ivec3 b) const
    { return a.x!=b.x ? a.x<b.x : a.z!=b.z ? a.z<b.z : a.y<b.y; }
  };
  std::shared_ptr<SettingsBudgetState> SettingsBudget{std::make_shared<SettingsBudgetState>()};
  std::shared_ptr<UConcurrentAllocationCountingResource> ControlMemory{
      std::make_shared<UConcurrentAllocationCountingResource>()};
  std::shared_ptr<UBufferAllocationBudget> BufferBudget;
  std::atomic<bool> BufferSerialMode{false};
  IUChunkPopulator &Populator;
  UChunkGenerationRegistry &Tokens;
  // A result keeps its slot while queued/running/ready or held by Tick.
  // Independent of the shared compute slot, which ends with the worker.
  std::shared_ptr<GenerationResultSourceOwner> ResultSources{std::make_shared<GenerationResultSourceOwner>()};
  std::shared_ptr<std::atomic<size_t>> RetainedResults{ResultSources,&ResultSources->count};
  std::shared_ptr<GenerationColumnSourceBank> GenerationSources{ResultSources,&ResultSources->bank};
  // Completed must outlive Pool (members destroy in reverse declaration order).
  UCompletedJobQueue<PendingResult> Completed;
  std::atomic<unsigned> PopulationWorkingStorageWitnesses{0};
  UJobThreadPool Pool;
  MarkChunkDirtyFn MarkDirty;
  ColumnMeshDirtyFn ColumnMeshDirty;
  UAllocationCountingResource MetadataMemory;
  std::pmr::set<PendingRequest, RequestCompare> Queue{&MetadataMemory};
  // One exact removable ordered index entry per authoritative live request.
  std::pmr::unordered_map<glm::ivec3, PendingRequest, IVec3Hash> QueuedRequests{&MetadataMemory};
  std::pmr::map<glm::ivec3,StateRecord,CoordinateLess> States{&MetadataMemory};
  size_t MetadataCapacity{2*kMaxActiveGenerationRequests};
  std::optional<glm::ivec3> MetadataRetirementCursor;
  std::pmr::unordered_map<glm::ivec3, ChunkGenerationToken, IVec3Hash> ActiveTokens{&MetadataMemory};
  std::pmr::unordered_map<glm::ivec3, uint64_t, IVec3Hash> ActiveRequestIds{&MetadataMemory};
  std::pmr::unordered_map<glm::ivec3, int, IVec3Hash> RequestPriorities{&MetadataMemory};
  std::pmr::unordered_map<glm::ivec3, int, IVec3Hash> InitialRequestPriorities{&MetadataMemory};
  std::pmr::unordered_map<glm::ivec3, uint64_t, IVec3Hash>
      RequestPriorityRefreshCounts{&MetadataMemory};
  uint64_t NextRequestQueueRevision{1};
  uint64_t CapacityRefused{0};
  double LastTickApplyMs{0.0};
  TickBatchStorageSnapshot TickBatchStorage;
  int LastCommitsThisFrame{0};
};

} // namespace cutum
