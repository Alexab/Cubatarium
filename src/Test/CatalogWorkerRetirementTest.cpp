#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/FluidTestHelpers.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "World/Chunks/ChunkLoadScheduler.h"
#include "Diagnostics/MemoryAccounting/CatalogStorageCensus.h"
#include "Diagnostics/MemoryAccounting/CatalogThreadReads.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include <nlohmann/json.hpp>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <set>
#include "Test/CatalogCooperativeOwners.h"
#include "Test/QueuedVersionFixture.h"
#include "Test/CatalogQueueOwnersCommon.h"
#include "Test/AllocatorOwnerGraphFixture.h"
#include "Test/AllocatorWorkerThreadFixture.h"
#include "Test/RuntimeNameStorageFixture.h"
#include "Test/GenerationProducerRetirementFixture.h"

// Ordinary-new refusal is thread-local. Concurrent worker setup is never
// charged to a single-thread observer or rejected by another thread's test.
namespace allocation_probe {thread_local bool refuse{},measure{};thread_local size_t attempts{},admitted_before_refusal{},measured_requests{},measured_bytes{};}
void *operator new(size_t n){if(allocation_probe::measure){++allocation_probe::measured_requests;allocation_probe::measured_bytes+=n;}if(allocation_probe::refuse && ++allocation_probe::attempts>allocation_probe::admitted_before_refusal)throw std::bad_alloc{};if(auto *p=std::malloc(std::max(n,size_t{1})))return p;throw std::bad_alloc{};}
void *operator new[](size_t n){return ::operator new(n);}
void operator delete(void *p)noexcept{std::free(p);}
void operator delete[](void *p)noexcept{std::free(p);}
void operator delete(void *p,size_t)noexcept{std::free(p);}
void operator delete[](void *p,size_t)noexcept{std::free(p);}
void *operator new(size_t n,const std::nothrow_t &)noexcept{try{return ::operator new(n);}catch(...){return nullptr;}}
void *operator new[](size_t n,const std::nothrow_t &)noexcept{try{return ::operator new(n);}catch(...){return nullptr;}}
void operator delete(void *p,const std::nothrow_t &)noexcept{std::free(p);}
void operator delete[](void *p,const std::nothrow_t &)noexcept{std::free(p);}

#include "Test/AllocatorReturnedControlsFixture.h"
#include "Test/GenerationSchedulerSourceFixture.h"

namespace cutum
{
struct CatalogWorkerRetirementProbe
{
  static bool Wait(UChunkLoadScheduler &scheduler)
  {return scheduler.Pool.WaitIdleFor(std::chrono::seconds(10));}
  static nlohmann::json WorkerStorage(AllocatorProbeRefusal probe)
  {
    using Json = nlohmann::json;
    struct Sample
    {
      std::thread::id thread;
      uint64_t builds{};
      size_t pipeline{}, names{}, engine{}, flags{}, merge{}, publication{};
      std::weak_ptr<const BoundSectionLightCapture> capture;
      bool replaced{};
    };
    RuntimeNameStorageProbe::Inputs inputs;
    std::array<std::array<Sample,4>,3> samples{};
    const std::array<BlockId,3> ids{5,1,8};
    const std::array<size_t,3> lengths{8192,7,16000};
    // Runs after the real scheduler returns its results, before each worker
    // freezes its storage packet. Never use the visit index as a thread ID.
    probe.prepareStorage = [&](int mode, size_t index) {
      auto &row = samples[mode][index];
      row.thread = std::this_thread::get_id();
      AllocatorOwnerCensus census(128);
      const auto view = InspectPipelineCallingThreadAllocators(census);
      const auto pipeline = InspectCallingThreadPipelineStorage();
      if (!view.pipeline_present || !pipeline.idle || !pipeline.supported) return false;
      row.builds = view.builds;
      for (const auto bytes : pipeline.requests) row.pipeline += bytes;
      const auto &flag = inputs.flags[4+mode];
      const auto start = InspectCallingThreadRuntimeNames();
      const auto growth = BoundEnvironmentFlagInsertion(start,flag.size(),true,true);
      if (IsEnvironmentFlagEnabled(flag.c_str()) != IsEnvironmentFlagEnabledUncached(flag.c_str())) return false;
      const auto inserted = InspectCallingThreadRuntimeNames();
      if (!growth.supported || growth.overflow || inserted.flags != start.flags+1 ||
          inserted.Total() > growth.requested) return false;
      const auto bound = BoundMergeNameAssignment(inserted,lengths[mode],true,true,true);
      const auto *name = inputs.first->GetTypeNameById(ids[mode]);
      const auto names = InspectCallingThreadRuntimeNames();
      if (!name || name->size()!=lengths[mode] || !bound.supported || bound.overflow ||
          names.Total()>bound.requested) return false;
      row.names = names.Total();
      row.flags = names.flags;
      row.merge = names.merge_name;
      // Synthetic CPU-only storage. No graphics context or GPU work.
      auto &trace = detail::CallingMeshPublicationThreadState().LastState;
      trace = *name;
      auto &entry = detail::CallingRenderThreadState().CpuWitnesses()[{0,0,0,0,BlockId{1}}];
      std::weak_ptr<const BoundSectionLightCapture> previous = entry.second;
      const bool hadPrevious = !previous.expired();
      entry.second = std::make_shared<BoundSectionLightCapture>();
      row.capture = entry.second;
      row.replaced = hadPrevious && previous.expired();
      const auto engine = InspectCallingThreadEngineStorage(true,true);
      row.engine = engine.Total();
      row.publication = engine.requests[static_cast<size_t>(EngineThreadCell::PublicationTrace)];
      return engine.supported && !engine.overflow && engine.capture_owners==1 && !row.capture.expired();
    };
    auto result = RunAllocatorWorkerThreadProbe(probe,true);
    const auto workers = result.at("workers").get<size_t>();
    for (size_t mode=0;mode<samples.size();++mode)
    {
      const auto &group = samples[mode];
      auto &summary = result["cases"][mode];
      size_t pipeline=0,names=0,engine=0;
      for (size_t i=0;i<workers;++i)
      {
        const auto &row = group[i];
        if (!row.capture.expired() || row.builds!=mode+1 || row.replaced!=(mode!=0))
          throw std::runtime_error("pipeline replacement or capture retirement");
        for (size_t j=0;j<i;++j)
          if (group[j].thread==row.thread) throw std::runtime_error("duplicate storage participant");
        if (mode)
        {
          const auto &prior = samples[mode-1];
          const auto end = prior.begin()+workers;
          const auto old = std::find_if(prior.begin(),end,[&](const Sample &s){return s.thread==row.thread;});
          if (old==end || row.flags!=old->flags+1 || (mode==1 && row.publication!=old->publication))
            throw std::runtime_error("worker identity or retained string history");
        }
        pipeline+=row.pipeline;names+=row.names;engine+=row.engine;
        summary["storage_rows"].push_back({{"builds",row.builds},{"pipeline",row.pipeline},{"names",row.names},
            {"engine",row.engine},{"flags",row.flags},{"merge",row.merge},{"publication",row.publication},
            {"replaced",row.replaced},{"retired",row.capture.expired()}});
      }
      if (summary["pipeline_storage_additional"]!=pipeline || summary["name_storage_additional"]!=names ||
          summary["engine_storage_additional"]!=engine || !names || !engine)
        throw std::runtime_error("worker packet union differs from owner snapshots");
    }
    result["storage_scope"]="Synthetic name and CPU capture loads between production jobs. Three seeds on the same workers.";
    return result;
  }
  static nlohmann::json GenerationControlLifetime()
  {
    using Scheduler = UChunkLoadScheduler;
    using Census = AllocatorOwnerCensus;
    using Kind = Census::Kind;
    constexpr size_t slots = Scheduler::kMaxRetainedGenerationResults;
    static_assert(slots == GenerationColumnSourceBank::Capacity && slots == 8);
    const auto require = [](bool ok, const char *why) {
      if (!ok) throw std::runtime_error(why);
    };
    struct Populator final : IUChunkPopulator
    {
      std::atomic<size_t> calls{};
      ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override
      {
        ++calls;
        ChunkPopulateResult result;
        result.coord = request.chunkCoord;
        result.token = request.token;
        result.buffer.SetBlock(result.coord * CHUNK_SIZE, 8);
        return result;
      }
    } populator;
    UBlockWorld world;
    UChunkGenerationRegistry tokens;
    size_t callbacks = 0;
    nlohmann::json phases = nlohmann::json::array();
    Scheduler scheduler(populator, tokens);
    ProceduralSettings settings;
    settings.MaxHeight = 16;
    const auto coord = [](size_t i) { return glm::ivec3(static_cast<int>(i), 0, 0); };
    const auto widths = Census::RequestWidths();
    const auto index = [](Kind k) { return static_cast<size_t>(k); };
    const size_t pair = widths[index(Kind::JobCounted)] + widths[index(Kind::ResultGuard)];
    const auto observe = [&](const char *name, size_t count, size_t queued) {
      const auto source = scheduler.GetGenerationOwnerSourceSnapshot();
      require(source.CountsComplete() && source.queued == queued && source.retained == count &&
              source.ready == count && source.source.leased == count, "generation slot and source counts");
      Census graph(128);
      graph.Scheduler(scheduler);
      const auto row = graph.Result(true);
      require(row.supported && !row.overflow && row.blocks[index(Kind::ResultCounter)] == 1 &&
              row.blocks[index(Kind::JobCounted)] == count && row.blocks[index(Kind::ResultGuard)] == count &&
              row.blocks[index(Kind::SettingsValue)] == count + queued, "distinct scheduler owners");
      require(row.covered_requests == count * pair &&
              row.covered_requests == scheduler.GetControlAllocationSnapshot().live_bytes,
              "covered job and result control bytes");
      phases.push_back({{"phase",name},{"retained",count},{"queued",queued},{"additional",row.additional_requests},
                        {"covered",row.covered_requests},{"blocks",row.blocks},{"excluded",row.covered}});
      return row;
    };
    const auto idle = observe("idle", 0, 0);
    for (size_t i = 0; i <= slots; ++i)
      require(scheduler.RequestLoad(coord(i), static_cast<int>(i), settings), "generation admission");
    observe("queued", 0, slots + 1);
    for (size_t i = 0; i < slots; ++i)
      require(scheduler.StartQueuedGenerationWorkers(1) == 1 && Wait(scheduler), "completion without apply");
    require(scheduler.StartQueuedGenerationWorkers(1) == 0, "ninth request waits for result capacity");
    const auto full = observe("full", slots, 1);
    {
      auto batch = scheduler.Completed.DrainAll();
      require(batch.size() == slots && scheduler.StartQueuedGenerationWorkers(1) == 0,
              "caller-held results retain physical capacity");
      std::weak_ptr<UConcurrentAllocationCountingResource> origin = scheduler.ControlMemory;
      Census omitted(128), joined(128);
      omitted.Scheduler(scheduler);
      joined.SchedulerWithReturned(scheduler, batch, origin);
      const auto returned = joined.Result(true);
      require(!omitted.Result(true).supported && returned.supported && returned.blocks == full.blocks &&
              returned.covered == full.covered && returned.additional_requests == full.additional_requests &&
              returned.covered_requests == full.covered_requests, "caller batch transfers ownership once");
      std::array<bool, slots> seen{};
      for (const auto &item : batch)
      {
        const auto &guard = item.resultSlot;
        require(guard && guard->source == scheduler.GenerationSources && guard->count == scheduler.RetainedResults &&
                !guard->count.owner_before(guard->source) && !guard->source.owner_before(guard->count) &&
                guard->ticket.index < slots && !seen[guard->ticket.index], "distinct tickets on shared owner");
        seen[guard->ticket.index] = true;
      }
      for (auto &item : batch) scheduler.Completed.Push(std::move(item));
    }
    scheduler.Cancel(coord(slots - 1), "retirement_fixture");
    observe("cancel_waiting_for_tick", slots, 1);
    scheduler.SetMarkDirtyFn([&](glm::ivec3 at, int, int, bool) {
      if (++callbacks != 1) return;
      const auto s = scheduler.GetGenerationOwnerSourceSnapshot();
      Census incomplete(128);
      incomplete.Scheduler(scheduler);
      require(at == coord(0) && scheduler.IsCommitted(at) && s.ready == 0 && s.retained == slots &&
              s.source.leased == slots && scheduler.GetTickBatchStorageSnapshot().count == slots &&
              scheduler.GetControlAllocationSnapshot().live_bytes == full.covered_requests &&
              !incomplete.Result(true).supported, "real Tick retains caller batch through installation");
    });
    scheduler.Tick(world, 1, 0);
    require(callbacks == 1 && !scheduler.IsCommitted(coord(slots - 1)), "one install and one stale drop");
    observe("deferred", slots - 2, 1);
    require(scheduler.StartQueuedGenerationWorkers(1) == 1 && Wait(scheduler), "ninth request resumes");
    observe("resumed", slots - 1, 0);
    scheduler.Tick(world, static_cast<int>(slots), 0);
    const auto final = observe("retired", 0, 0);
    for (size_t i = 0; i <= slots; ++i)
    {
      const bool live = i != slots - 1;
      require(scheduler.IsCommitted(coord(i)) == live && (world.GetBlock(coord(i) * CHUNK_SIZE) == 8) == live,
              "exact committed terrain and cancelled column");
    }
    require(callbacks == slots && populator.calls == slots + 1 && final.blocks == idle.blocks &&
            final.additional_requests == idle.additional_requests && !scheduler.SettingsPayloadBytes() &&
            !scheduler.BufferReservedBytes() && !scheduler.Completed.DiscardedOverflow(), "all credits return to idle");
    return {{"phases",phases},{"widths",widths},{"calls",populator.calls.load()},{"installed",callbacks},
            {"caller_omission_rejected",true},{"tick_omission_rejected",true},{"final_credits_zero",true}};
  }
  static nlohmann::json GenerationBufferOwnership()
  {
    const auto check = [](bool ok, const char *message) {
      FluidTest::Expect(ok, "generation_buffer_ownership", message);
    };
    const auto write = [](UChunkBuffer &buffer, glm::ivec3 coord) {
      buffer.SetBlock(coord * CHUNK_SIZE + glm::ivec3(0, -48, 0), 8);
    };
    struct Populator final : IUChunkPopulator
    {
      UChunkBuffer foreign;
      catalog_queue_test::Gate gate;
      size_t scratch_bytes = 0;
      size_t refusal_attempts = 0;
      bool refuse_construction = true;

      ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override
      {
        ChunkPopulateResult result;
        const auto coord = request.chunkCoord;
        result.coord = coord;
        result.token = request.token;
        if (coord.x == 1)
        {
          result.buffer = std::move(foreign);
          return result;
        }
        if (coord.x == 3 && std::exchange(refuse_construction, false))
        {
          allocation_probe::attempts = 0;
#if defined(_MSVC_STL_VERSION)
          allocation_probe::admitted_before_refusal = 1;  // Accept the storage shell.
#else
          allocation_probe::admitted_before_refusal = 0;
#endif
          allocation_probe::refuse = true;
          try
          {
            result.buffer.SetBlock({coord.x * CHUNK_SIZE, -48, 0}, 8);
          }
          catch (const std::bad_alloc &)
          {
            allocation_probe::refuse = false;
            refusal_attempts = allocation_probe::attempts;
            throw;
          }
          allocation_probe::refuse = false;
          FluidTest::Expect(false, "generation_buffer_ownership", "the controlled request was not refused");
        }
        result.buffer.SetBlock({coord.x * CHUNK_SIZE, -48, 0}, 8);
        if (coord.x == 2)
        {
          UChunkBuffer scratch(result.buffer);
          for (int i = 0; i < 64; ++i)
            scratch.SetBlock({i, -47, 0}, 8);
          scratch_bytes = scratch.GetOwnedAllocationBytes();
          gate.Pause();
        }
        return result;
      }
    } populator;
    UChunkBuffer reference;
    write(reference, {0, 0, 0});
    const size_t one = reference.GetOwnedAllocationBytes();
    const auto foreign_budget = std::make_shared<UBufferAllocationBudget>(512 * 1024, true);
    {
      UBufferBudgetScope foreign_scope({foreign_budget, std::make_shared<BufferBudgetJob>()});
      write(populator.foreign, {1, 0, 0});
    }
    check(foreign_budget->LiveRequestedBytes() == one, "independent budget owns the foreign buffer");

    UChunkGenerationRegistry tokens;
    UChunkLoadScheduler scheduler(populator, tokens, true);
    UBlockWorld world;
    ProceduralSettings settings;
    settings.MinHeight = -48;
    settings.MaxHeight = -33;
    const auto submit = [&](int x) {
      check(scheduler.RequestLoad({x, 0, 0}, x, settings) &&
                scheduler.StartQueuedGenerationWorkers(1) == 1, "schedule one real generation task");
    };
    const auto matches = [](const auto &phase, size_t ready, size_t backing, size_t in_budget, size_t total) {
      return phase.ready == ready && phase.backing.requested == backing &&
          phase.ready_budget_backing.requested == in_budget && phase.live_budget_backing == total &&
          !phase.backing.overflow && !phase.ready_budget_backing.overflow;
    };
    submit(0);
    check(Wait(scheduler), "first generation result reaches ready");
    submit(1);
    check(Wait(scheduler), "result borrowed from a different budget reaches ready");
    check(matches(scheduler.InspectReadyStorage(), 2, 2 * one, one, one),
          "ready backing counts both results but overlaps this budget once");

    submit(2);
    populator.gate.Wait();
    const auto active = scheduler.InspectReadyStorage();
    const size_t scratch = populator.scratch_bytes;
    check(scratch > one && matches(active, 2, 2 * one, one, 2 * one + scratch),
          "live output and copied scratch overlap the two ready results");
    const auto reserved = scheduler.BufferReservedBytes();
    check(reserved > *active.live_budget_backing,
          "rounded reservations remain separate from allocator requests");
    populator.gate.Release();
    check(Wait(scheduler), "running result is delivered to ready");
    check(matches(scheduler.InspectReadyStorage(), 3, 3 * one, 2 * one, 2 * one),
          "delivery drops scratch and counts the moved result in both overlapping views");

    submit(3);
    check(Wait(scheduler) && populator.refusal_attempts > 0 &&
              matches(scheduler.InspectReadyStorage(), 4, 3 * one, 2 * one, 2 * one),
          "partial allocation rollback retires its backing and retains one retry");
    size_t apply_samples = 0;
    scheduler.SetMarkDirtyFn([&](glm::ivec3, int, int, bool) {
      ++apply_samples;
      check(matches(scheduler.InspectReadyStorage(), 0, 0, 0, 2 * one),
            "the tick owns the returned buffers until the drain finishes");
    });
    scheduler.Tick(world, 4, 0);
    check(apply_samples == 3 && scheduler.GetPendingQueueCount() == 1 &&
              foreign_budget->LiveRequestedBytes() == 0 &&
              matches(scheduler.InspectReadyStorage(), 0, 0, 0, 0),
          "delivery frees all drained backing and keeps the original refused demand queued");
    scheduler.SetMarkDirtyFn({});
    check(scheduler.StartQueuedGenerationWorkers(1) == 1 && Wait(scheduler) &&
              matches(scheduler.InspectReadyStorage(), 1, one, one, one),
          "the standard retry owns exactly one healthy result");
    scheduler.Tick(world, 1, 0);
    check(scheduler.IsCommitted({3, 0, 0}) && world.GetBlock({3 * CHUNK_SIZE, -48, 0}) == 8 &&
              scheduler.BufferReservedBytes() == 0 &&
              matches(scheduler.InspectReadyStorage(), 0, 0, 0, 0),
          "retry applies the current world data and releases its backing and reservation");

    UChunkLoadScheduler ordinary(populator, tokens);
    check(!ordinary.InspectReadyStorage().live_budget_backing,
          "ordinary scheduling leaves the shared request counter disabled");
    return {{"schema", "generation-buffer-ownership.v1"}, {"status", "PASS"},
            {"single_result_requested_bytes", one}, {"scratch_requested_bytes", scratch},
            {"overlap_ready_all_bytes", active.backing.requested},
            {"overlap_ready_in_budget_bytes", active.ready_budget_backing.requested},
            {"overlap_live_budget_bytes", *active.live_budget_backing},
            {"overlap_reserved_bytes", reserved}, {"drain_samples", apply_samples},
            {"controlled_refusal_attempts", populator.refusal_attempts}, {"retired_live_bytes", 0}};
  }

  static nlohmann::json ResidentGenerationProgress()
  {
    using Json = nlohmann::json;
    const auto check = [](bool ok, const char *message) {
      FluidTest::Expect(ok, "resident_generation_progress", message);
    };
    const auto cell = [](glm::ivec3 coord) { return glm::ivec3(coord.x * CHUNK_SIZE, -48, coord.z * CHUNK_SIZE); };
    struct BorderPopulator final : IUChunkPopulator
    {
      std::atomic<int> calls{0};
      std::atomic<uint32_t> latestSeed{0};
      ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override
      {
        ++calls;
        latestSeed = request.settings.Seed;
        const auto coord = request.chunkCoord;
        ChunkPopulateResult result;
        result.coord = coord;
        result.token = request.token;
        result.buffer.SetBlock({coord.x * CHUNK_SIZE, -48, coord.z * CHUNK_SIZE}, 8);
        if (coord.x >= 10)
          result.buffer.SetBlock({coord.x * CHUNK_SIZE, -48, -CHUNK_SIZE}, 8);
        return result;
      }
    } populator;
    UChunkGenerationRegistry tokens;
    UChunkLoadScheduler scheduler(populator, tokens);
    UBlockWorld world;
    auto &chunks = world.GetChunkManager();
    ProceduralSettings settings;
    settings.MinHeight = -48;
    settings.MaxHeight = -33;
    settings.Seed = 41;
    const glm::ivec3 resident(0), cold(2, 0, 0);
    world.SetBlock(cell(resident) + glm::ivec3(1, 0, 1), 8);
    constexpr auto slots = UChunkLoadScheduler::kMaxRetainedGenerationResults;
    const glm::ivec3 recycled(9 + static_cast<int>(slots), 0, 0);
    auto original_requested_at = std::chrono::steady_clock::time_point{};
    uint64_t original_token = 0;
    for (size_t i = 0; i < slots; ++i)
    {
      const glm::ivec3 home(10 + static_cast<int>(i), 0, 0);
      world.SetBlock(cell(home) + glm::ivec3(1, 0, 1), 8);
      check(scheduler.RequestLoad(home, static_cast<int>(i), settings, {2, 3}, true, 9500 + i),
            "admit each exact generation request");
      if (home == recycled)
      {
        const auto &request = scheduler.QueuedRequests.at(home);
        original_requested_at = request.requestedAt;
        original_token = request.token.sequence;
      }
      check(scheduler.StartQueuedGenerationWorkers(1) == 1 && Wait(scheduler),
            "all eight workers have produced ready cross-column outputs");
    }
    const auto limit = chunks.GetResidentTerrainColumnCount();
    check(scheduler.GetCompletedReadyCount() == slots && scheduler.GetRetainedGenerationResultCount() == slots &&
              scheduler.RequestLoad(cold, -2, settings) && scheduler.RequestLoad(resident, -1, settings),
          "cold and resident requests wait behind the full completion queue");
    const auto completed_storage = scheduler.InspectReadyStorage();
    UChunkBuffer reference_buffer;
    reference_buffer.SetBlock({0, -48, 0}, 8);
    reference_buffer.SetBlock({0, -48, -CHUNK_SIZE}, 8);
    const size_t ready_reservation = scheduler.BufferReservedBytes();
    check(completed_storage.ready == slots && completed_storage.capacity >= slots &&
              completed_storage.backing.supported && !completed_storage.backing.overflow &&
              completed_storage.backing.requested == slots * reference_buffer.GetOwnedAllocationBytes() &&
              completed_storage.backing.requested > 0 && completed_storage.backing.requested < ready_reservation,
          "ready generation backing matches independently populated buffers and its bounded reservation");
    scheduler.Tick(world, 1, 1, 0.0, false, limit);
    const auto retained = scheduler.GetRetainedGenerationResultCount();
    const bool room = retained == slots - 1 && scheduler.GetPendingQueueCount() == 3 &&
                      chunks.GetResidentTerrainColumnCount() == limit;
    Json report = {{"schema", "resident-generation-progress.v1"}, {"status", "FAIL"},
                   {"retained_after_pressure", retained}, {"requests_after_pressure", scheduler.GetPendingQueueCount()},
                   {"resident_commits_first_tick", scheduler.GetLastCommitsThisFrame()}, {"terrain_limit", limit}};
    if (!room)
      return report;

    const glm::ivec3 witness(recycled.x, 0, -1);
    const auto &parked = scheduler.QueuedRequests.at(recycled);
    check(parked.blockedColumn == witness && parked.token.sequence == original_token &&
              parked.requestedAt == original_requested_at && parked.demandId == 9500 + slots - 1 &&
              parked.settings->value.Seed == 41 && parked.hasColumnOrigin && parked.columnOrigin == glm::ivec2(2, 3),
          "recycled result keeps its exact request and cold neighboring column");
    auto changed = settings;
    changed.Seed = 500;
    check(scheduler.RequestLoad(recycled, -3, changed, {8, 7}, true, 30000), "coalesce a newer priority into the parked request");
    scheduler.Tick(world, 1, 1, 0.0, false, limit);
    check(Wait(scheduler), "resident continuation finishes its worker");
    scheduler.Tick(world, 1, 0, 0.0, false, limit);
    check(scheduler.IsCommitted(resident) && world.GetBlock(cell(resident)) == 8 &&
              populator.calls == slots + 1 && !chunks.HasResidentTerrainColumn(cold) &&
              scheduler.GetRetainedGenerationResultCount() == slots - 1,
          "resident request advances past both higher-priority cold and parked requests at capacity");
    for (int tick = 0; tick < 8; ++tick)
      scheduler.Tick(world, 1, 1, 0.0, false, limit);
    check(populator.calls == slots + 1 && scheduler.GetPendingQueueCount() == 2,
          "unchanged residency causes no regeneration of a deferred result");

    chunks.RemoveChunk({10, -3, 0});
    world.SetBlock(cell(witness) + glm::ivec3(1, 0, 1), 8);
    check(chunks.GetResidentTerrainColumnCount() == limit, "another producer provides the exact neighbor at the same count");
    scheduler.Tick(world, 0, 1, 0.0, false, limit);
    check(Wait(scheduler), "original parked request runs once its neighbor exists");
    check(scheduler.GetRetainedGenerationResultCount() == slots, "same-capacity reactivation uses the freed result slot");
    scheduler.Tick(world, 1, 0, 0.0, false, limit);
    check(scheduler.IsCommitted(recycled) && world.GetBlock(cell(witness)) == 8 && populator.latestSeed == 41 &&
              tokens.Current(recycled).sequence == original_token && chunks.GetResidentTerrainColumnCount() == limit,
          "resident neighbor resumes the original immutable request at the same capacity");

    chunks.RemoveChunk({resident.x, -3, resident.z});
    scheduler.Tick(world, 0, 1, 0.0, false, limit);
    check(Wait(scheduler), "cold work resumes after a terrain slot becomes available");
    scheduler.Tick(world, 1, 0, 0.0, false, limit);
    check(scheduler.IsCommitted(cold) && world.GetBlock(cell(cold)) == 8 && chunks.GetResidentTerrainColumnCount() == limit,
          "the original cold successor commits below the threshold");
    scheduler.CancelAllPending();
    const bool retired = scheduler.GetRetainedGenerationResultCount() == 0 && scheduler.BufferReservedBytes() == 0 &&
                         scheduler.SettingsPayloadBytes() == 0 && scheduler.Completed.DiscardedOverflow() == 0;
    check(retired, "all generation credits and settings retire");
    const auto retired_storage = scheduler.InspectReadyStorage();
    check(retired_storage.ready == 0 && retired_storage.backing.requested == 0 &&
              retired_storage.slots.requested == completed_storage.slots.requested,
          "retirement clears generation payloads and preserves reusable queue slots");
    report.update({{"status", "PASS"}, {"resident_progress", true}, {"no_regeneration_while_blocked", true},
                   {"exact_same_capacity_retry", true}, {"original_cold_successor", true}, {"owners_retired", true},
                   {"worker_calls", populator.calls.load()},
                   {"ready_buffer_heap_bytes", completed_storage.backing.requested},
                   {"ready_admission_reserved_bytes", ready_reservation},
                   {"ready_slot_heap_bytes", completed_storage.slots.requested},
                   {"ready_buffer_heap_after_retirement", retired_storage.backing.requested}});
    return report;
  }
  static nlohmann::json ControlRefusal(bool baseline) {
    using Json=nlohmann::json;
    struct EmptyPopulator final: IUChunkPopulator {
      std::atomic<size_t> calls{};
      ChunkPopulateResult Populate(const ChunkPopulateRequest &r)override {
        ++calls;ChunkPopulateResult value;value.coord=r.chunkCoord;value.token=r.token;return value;
      }
    };
    Json rows=Json::array();bool pass=true;
    // The fourth old-code refusal escapes the worker and terminates the
    // baseline process. Preserve that subprocess separately from these rows.
    for(size_t prefix=0;prefix<(baseline?3:4);++prefix){
      EmptyPopulator populator;UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(populator,tokens);
      ProceduralSettings settings;settings.MaxHeight=16;const glm::ivec3 coord{17,0,int(prefix)};
      if(!scheduler.RequestLoad(coord,3,settings))std::abort();
      const auto original=*scheduler.Queue.begin();size_t attempts{};const auto main_thread=std::this_thread::get_id();
      scheduler.ControlMemory->SetBeforeAllocationFn([&](size_t){if(attempts++>=prefix){
        if(!baseline && std::this_thread::get_id()==main_thread)allocation_probe::refuse=true;
        throw std::bad_alloc{};
      }});
      bool threw=false;int started{};
      allocation_probe::attempts=0;
      try{started=scheduler.StartQueuedGenerationWorkers(1);}catch(const std::bad_alloc &){threw=true;}
      const auto rollback_attempts=allocation_probe::attempts;allocation_probe::refuse=false;
      if(!Wait(scheduler))std::abort();
      scheduler.ControlMemory->SetBeforeAllocationFn({});
      const auto retained_before_tick=scheduler.GetRetainedGenerationResultCount();
      UBlockWorld world;scheduler.Tick(world,1,0);
      const auto work=UPipelineAdmission::Get().WorkSlotsInUse();
      const auto retained=scheduler.GetRetainedGenerationResultCount();
      const bool exact=scheduler.Queue.size()==1 && scheduler.QueuedRequests.size()==1 &&
        scheduler.Queue.begin()->settings==original.settings && scheduler.Queue.begin()->requestId==original.requestId &&
        scheduler.Queue.begin()->token.sequence==original.token.sequence && scheduler.Queue.begin()->priority==original.priority;
      bool retry=false;
      if(!baseline && exact && !retained && !work){
        retry=scheduler.StartQueuedGenerationWorkers(1)==1 && Wait(scheduler);
        scheduler.Tick(world,1,0);
        retry=retry && scheduler.IsCommitted(coord) && scheduler.GetRetainedGenerationResultCount()==0 &&
          UPipelineAdmission::Get().WorkSlotsInUse()==0 && scheduler.GetControlAllocationSnapshot().live_bytes==0 && populator.calls==1;
      }
      const bool clean=!threw && !retained && !work && exact && retry && !rollback_attempts;
      const bool reproduced=prefix==0 ? threw && retained==1 : prefix==1 ? threw && work==1 :
        prefix==2 ? threw && !exact : !threw && !exact && populator.calls==0;
      pass=pass && (baseline?reproduced:clean);
      rows.push_back({{"prefix",prefix},{"attempts",attempts},{"started",started},{"threw",threw},
        {"retained_before_tick",retained_before_tick},{"retained_after_tick",retained},{"work_after_idle",work},
        {"same_request_queued",exact},{"exact_retry_committed",retry},{"rollback_new_attempts",rollback_attempts},{"baseline_reproduced",reproduced}});
      // Baseline-only repair of the measured counters after worker retirement.
      if(baseline){scheduler.RetainedResults->store(0);while(UPipelineAdmission::Get().WorkSlotsInUse())UPipelineAdmission::Get().ReleaseWorkSlot();}
      scheduler.CancelAllPending(std::chrono::seconds(10));
    }
    return {{"schema","scheduler-control-refusal.v1"},{"status",pass?(baseline?"REPRODUCED":"PASS"):"FAIL"},{"cases",rows}};
  }
};
}

namespace
{
using namespace cutum;
using Json=nlohmann::json;
namespace fs=std::filesystem;
constexpr const char *Name="catalog_worker_retirement_test";
constexpr auto Deadline=std::chrono::seconds(10);
void Check(bool value,const char *message){FluidTest::Expect(value,Name,message);}
void Write(const fs::path &path,const std::string &value)
{std::ofstream out(path);out<<value;Check(bool(out),"fixture write");}
void Publish(const fs::path &root,int version)
{
  Write(root/"pack.json","{\"id\":\"retirement_"+std::to_string(version)+"\"}");
  Write(root/"features.json","{}");
  Write(root/"refs.json",R"({"slots":{"stone":{"block_names":["stone"]}}})");
  Check(UWorldGenPack::LoadFromDirectory(root.string()),"real pack publication");
  Check(UObjectFeatureConfigStorage::LoadFromFile(root/"features.json"),"real features publication");
  Check(UWorldGenRefs::LoadFromFile(root/"refs.json"),"real refs publication");
}
struct Probe
{
  std::weak_ptr<const WorldGenPack> pack;
  std::weak_ptr<const ObjectFeatureConfig> features;
  std::weak_ptr<const WorldGenRefsCatalog> refs;
  std::array<std::weak_ptr<const BlockDefinitionCatalog>,3> blocks;
  std::weak_ptr<const WorldObjectDefinition> prefab;
  size_t name_bytes{};
  std::thread::id thread;
  size_t Live()const
  {size_t n=!pack.expired()+!features.expired()+!refs.expired()+!prefab.expired();for(const auto &p:blocks)n+=!p.expired();return n;}
};
size_t ReaderCount()
{
  size_t n=bool(UWorldGenPack::GetThreadReadSnapshot())+bool(UObjectFeatureConfigStorage::GetThreadReadSnapshot())+
      bool(UWorldGenRefs::GetThreadReadSnapshot())+bool(UObjectLibrary::GetThreadReadSnapshot());
  for(const auto &p:UBlockDefinitionStorage::GetThreadReadSnapshots())n+=bool(p);return n;
}
bool Empty(){return ReaderCount()==0 && ExternalStringCapacityBytes(UBlockRegistry::GetThreadNameForCensus())==0;}
// All access is by the owning worker. Main receives only weak probes after a
// mutex/CV barrier; there is no foreign-thread TLS traversal.
Probe Fill(const fs::path &objects)
{
  Probe p;p.thread=std::this_thread::get_id();
  (void)UWorldGenPack::Get();(void)UObjectFeatureConfigStorage::Get();(void)UWorldGenRefs::GetSlot("stone");
  p.pack=UWorldGenPack::GetThreadReadSnapshot();p.features=UObjectFeatureConfigStorage::GetThreadReadSnapshot();p.refs=UWorldGenRefs::GetThreadReadSnapshot();
  for(int i=0;i<3;++i){
    auto storage=std::make_shared<UBlockDefinitionStorage>();
    BlockDefinition d;d.Name=i==0?std::string(64*1024,'n'):"stone";d.Physics=BlockPhysicsProfile::Solid();
    storage->ReplaceAll({{8,d}},{{d.Name,8}});p.blocks[i]=storage->GetCatalogSnapshot();
    if(i==0){(void)storage->GetById(8);UBlockRegistry registry(nullptr,storage);(void)registry.GetTypeNameById(8);}
    if(i==1)(void)storage->GetByName(d.Name);
    if(i==2){
      (void)storage->GetByIdFast(8);UBlockRegistry registry(nullptr,storage);
      UObjectLibrary library;library.LoadMerged(objects,{},registry);
      Check(library.Get("probe")!=nullptr,"real prefab convenience read");p.prefab=UObjectLibrary::GetThreadReadSnapshot();
    }
  }
  p.name_bytes=ExternalStringCapacityBytes(UBlockRegistry::GetThreadNameForCensus());
  Check(p.Live()==7 && p.name_bytes>=64*1024+1,"all seven distinct convenience roots and copied name filled");
  return p;
}
class Populator final:public IUChunkPopulator
{
public:
  fs::path objects;
  std::mutex mutex;std::condition_variable cv;
  std::array<Probe,4> probes{};
  size_t entered{},finished{},cancelled{},dirty_entries{};bool release{},budget{},discard{};
  ChunkPopulateResult Populate(const ChunkPopulateRequest &request)override
  {
    const bool clean=Empty();auto p=Fill(objects);
    {
      std::unique_lock lock(mutex);Check(entered<probes.size(),"bounded host worker observations");
      if(!clean)++dirty_entries;
      probes[entered++]=std::move(p);cv.notify_all();
      Check(cv.wait_for(lock,Deadline,[&]{return release;}),"worker gate deadline");
      if(request.shouldCancel && request.shouldCancel())++cancelled;
      ++finished;
    }
    if(budget)throw UBufferBudgetExceeded{};
    ChunkPopulateResult result;result.coord=request.chunkCoord;result.token=request.token;result.discarded=discard;return result;
  }
  void Wait(size_t count)
  {std::unique_lock lock(mutex);Check(cv.wait_for(lock,Deadline,[&]{return entered==count;}),"all host workers reached gate");}
  void Release(){std::lock_guard lock(mutex);release=true;cv.notify_all();}
  void Reset(){std::lock_guard lock(mutex);entered=finished=cancelled=dirty_entries=0;release=false;probes={};}
};
Json Scenario(const fs::path &root,int version,bool baseline,bool cancel,bool budget)
{
  Publish(root,version);
  Populator populator;populator.objects=root/"objects";populator.budget=budget;
  UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(populator,tokens);
  const auto workers=ComputeWorkerThreadCount(JobPoolKind::ChunkGeneration);
  Check(workers>=1 && workers<=4,"declared host generation worker bound");
  ProceduralSettings settings;settings.MaxHeight=16;
  for(size_t i=0;i<workers;++i)Check(scheduler.RequestLoad({int(i),0,version},int(i),settings),"scheduler accepts distinct request");
  Check(scheduler.StartQueuedGenerationWorkers(int(workers))==workers,"all host workers scheduled");
  populator.Wait(workers);
  for(size_t i=0;i<workers;++i)for(size_t j=0;j<i;++j)Check(populator.probes[i].thread!=populator.probes[j].thread,"barrier occupies different actual workers");
  Publish(root,version+1);
  for(size_t i=0;i<workers;++i)Check(populator.probes[i].Live()==7,"old payload alive during task after replacement");
  if(cancel)for(size_t i=0;i<workers;++i)scheduler.Cancel({int(i),0,version});
  populator.Release();Check(CatalogWorkerRetirementProbe::Wait(scheduler),"scheduler idle includes callable retirement");
  size_t live{};for(size_t i=0;i<workers;++i)live+=populator.probes[i].Live();
  Check(live==(baseline?7*workers:0),baseline?"baseline exposes seven idle reader roots per worker":"idle workers retain no old convenience payload");
  Check(populator.finished==workers && populator.cancelled==(cancel?workers:0),"normal/token cancellation outcomes observed");
  Check(UPipelineAdmission::Get().WorkSlotsInUse()==0,"all captured work slots retired at idle");
  Json result={{"workers",workers},{"live_old_reader_slots_after_idle",live},{"filled_slots",7*workers},{"name_bytes_per_worker",populator.probes[0].name_bytes},{"cancel",cancel},{"budget_refusal",budget}};
  if(!baseline){
    Check(populator.dirty_entries==0,"fresh workers enter with empty readers/name");
    UBlockWorld world;scheduler.Tick(world,int(workers),0);
    if(budget){
      Check(scheduler.GetPendingQueueCount()==workers,"caught budget refusal preserves all exact retry requests");
      populator.budget=false;
      for(size_t i=0;i<workers;++i){
        populator.Reset();Check(scheduler.StartQueuedGenerationWorkers(1)==1,"actual serial retry admitted");populator.Wait(1);
        Publish(root,version+2+int(i));populator.Release();Check(CatalogWorkerRetirementProbe::Wait(scheduler),"retry idle deadline");
        Check(populator.probes[0].Live()==0 && populator.dirty_entries==0,"retry enters clean and retires all old reader payload");
        scheduler.Tick(world,1,0);
      }
      for(size_t i=0;i<workers;++i)Check(scheduler.IsCommitted({int(i),0,version}),"exact refused coordinate completes on retry");
      result["exact_retries_committed"]=workers;
    }else if(!cancel){
      for(size_t i=0;i<workers;++i)Check(scheduler.IsCommitted({int(i),0,version}),"normal result commits");
      for(int round=0;round<8;++round){
        populator.Reset();populator.discard=round%2!=0;
        const int z=100+round;Publish(root,200+2*round);
        for(size_t i=0;i<workers;++i)Check(scheduler.RequestLoad({int(i),0,z},int(i),settings),"repeated same-pool request");
        Check(scheduler.StartQueuedGenerationWorkers(int(workers))==workers,"repeated full worker overlap");populator.Wait(workers);
        Publish(root,201+2*round);populator.Release();Check(CatalogWorkerRetirementProbe::Wait(scheduler),"repeated idle deadline");
        for(size_t i=0;i<workers;++i)Check(populator.probes[i].Live()==0,"repeated publication retires reader payload");
        Check(populator.dirty_entries==0,"each reused worker has empty slots/name on next task");scheduler.Tick(world,int(workers),0);
        for(size_t i=0;i<workers;++i)Check(scheduler.IsCommitted({int(i),0,z})==!populator.discard,"success/discard terminal state retained");
      }
      result["same_pool_full_overlap_rounds"]=9;result["success_and_discard_terminal_states"]=true;
    }
  }
  scheduler.CancelAllPending(Deadline);Check(scheduler.GetRetainedGenerationResultCount()==0,"completed/retry input owners retired");
  return result;
}
Json ExplicitOwners(const fs::path &root)
{
  Publish(root,500);const auto probe=Fill(root/"objects");
  std::array<std::shared_ptr<const void>,7> owners={UWorldGenPack::GetThreadReadSnapshot(),UObjectFeatureConfigStorage::GetThreadReadSnapshot(),
      UWorldGenRefs::GetThreadReadSnapshot(),UObjectLibrary::GetThreadReadSnapshot()};
  {const auto blocks=UBlockDefinitionStorage::GetThreadReadSnapshots();for(size_t i=0;i<3;++i)owners[4+i]=blocks[i];}
  auto snapshot=CaptureWorldGenContentSnapshot();
  {
    UWorldGenContentPinScope pin(snapshot);Publish(root,501);
    allocation_probe::attempts=0;allocation_probe::refuse=true;ReleaseCallingThreadCatalogReads();ReleaseCallingThreadCatalogReads();allocation_probe::refuse=false;
    Check(allocation_probe::attempts==0 && Empty(),"persistent-refusal release is nonallocating and idempotent");
    Check(GetPinnedWorldGenContent()==&pin.Get() && &UWorldGenPack::Get()==snapshot.Pack.get() &&
        &UObjectFeatureConfigStorage::Get()==snapshot.Features.get() && UWorldGenRefs::GetSlot("stone")==&snapshot.Refs->at("stone"),"release preserves active pin and its exact immutable payload");
    Check(Empty() && probe.Live()==7,"pinned reads do not repopulate convenience slots;explicit snapshots preserve all old payload");
    const auto *prefab=static_cast<const WorldObjectDefinition *>(owners[3].get());
    Check(prefab->voxels.size()==1 && prefab->voxels[0].offset==glm::ivec3(1,2,3) && prefab->voxels[0].Id==8,"escaped prefab retains independent authored values");
  }
  snapshot={};
  std::mutex mutex;std::condition_variable cv;bool ready{},release{};
  std::thread last([held=std::move(owners),&mutex,&cv,&ready,&release]()mutable{
    std::unique_lock lock(mutex);ready=true;cv.notify_one();Check(cv.wait_for(lock,Deadline,[&]{return release;}),"escaped owner gate");
    held={};
  });
  {std::unique_lock lock(mutex);Check(cv.wait_for(lock,Deadline,[&]{return ready;}),"escaped owner received");Check(probe.Live()==7,"last explicit roots transferred to another thread");release=true;cv.notify_one();}
  last.join();Check(probe.Live()==0,"last cross-thread explicit owner retires all payload");
  auto definitions=std::make_shared<UBlockDefinitionStorage>();BlockDefinition block;block.Name="fast_after_release";definitions->ReplaceAll({{9,block}},{{block.Name,9}});
  Check(definitions->GetByIdFast(9)->Name==block.Name,"fast cache first read");ReleaseCallingThreadCatalogReads();
  Check(definitions->GetByIdFast(9)->Name==block.Name,"same-owner same-revision fast cache reloads after release");ReleaseCallingThreadCatalogReads();
  const auto unwind=Fill(root/"objects");Publish(root,502);
  try{UCatalogThreadReadsScope scope;throw 7;}catch(int value){Check(value==7,"standalone caught unwind preserved");}
  Check(Empty() && unwind.Live()==0,"scope unwind releases readers/name");
  bool fresh_clean{};std::thread fresh([&]{allocation_probe::attempts=0;allocation_probe::refuse=true;ReleaseCallingThreadCatalogReads();allocation_probe::refuse=false;fresh_clean=Empty() && allocation_probe::attempts==0;});fresh.join();
  Check(fresh_clean,"fresh-thread release initializes no ordinary-new request");
  return {{"explicit_roots",7},{"last_cross_thread_payloads",0},{"active_pin_preserved",true},{"release_new_attempts",0},{"fast_same_revision_reload",true},{"caught_scope_unwind",true},{"fresh_thread_release",true}};
}
Json RuntimeDomain()
{
  static_assert(sizeof(BiomeKeyRef)==sizeof(std::shared_ptr<const BiomeKey>));
  auto storage=std::make_shared<UBlockDefinitionStorage>();BlockDefinition first;first.Name="first";first.DisplayName=std::string(4096,'a');
  storage->ReplaceAll({{8,first}},{{first.Name,8}});
  auto retained=std::make_shared<UBlockDefinitionStorage>(*storage);
  std::weak_ptr<const BlockDefinitionCatalog> old=storage->GetCatalogSnapshot();
  BlockDefinition second;second.Name="second";second.DisplayName=std::string(8192,'b');storage->ReplaceAll({{9,second}},{{second.Name,9}});
  CatalogRuntimeDomain domain;domain.BlockStorage(storage,"current");domain.BlockStorage(retained,"retained-copy");
  const auto union_census=domain.Catalogs();
  Check(union_census.Objects(CatalogObjectKind::BlockStorage)==2 && union_census.Objects(CatalogObjectKind::Blocks)==2,"distinct live storage wrappers expose old/current immutable catalogs");
  for(int i=0;i<64;++i){domain.BlockStorage(retained);domain.BlockStorage(storage);}
  Check(domain.Catalogs().known_storage_bytes==union_census.known_storage_bytes && domain.Catalogs().shared_owners==union_census.shared_owners,"64 resource aliases/permutations count storage/catalog payload once");
  retained.reset();Check(old.expired(),"domain inspector never retains strong storage/catalog payload");

  const BiomeKey name=std::string(32768,'k');
  auto registry=std::make_shared<UBiomeDefinitionRegistry>(std::vector<BiomeKey>{name});
  auto pack=std::make_shared<WorldGenPack>();pack->BiomeRegistry=registry;
  std::weak_ptr<const WorldGenPack> old_pack=pack;
  std::weak_ptr<const UBiomeDefinitionRegistry> old_registry=registry;
  BiomeKeyRef escaped;
  {WorldGenContentSnapshot content;content.Pack=pack;content.Biomes=registry;UWorldGenContentPinScope pin(std::move(content));escaped=BiomeKeyRefForHandle(registry->Find(name));}
  registry.reset();pack.reset();
  Check(old_pack.expired() && !old_registry.expired() && escaped.Get()==name,"real pinned key API retains registry after Pack payload retires");
  const std::vector<std::weak_ptr<const UBiomeDefinitionRegistry>> candidates{old_registry};
  CatalogRuntimeDomain biome_domain;biome_domain.BiomeAlias(escaped,candidates);
  const auto biome_census=biome_domain.Catalogs();
  Check(biome_domain.Supported() && biome_census.Objects(CatalogObjectKind::Pack)==0 && biome_census.Objects(CatalogObjectKind::Biomes)==1 && biome_census.text_bytes>=2*(name.size()+1),"escaped registry alias adds full registry vector/name-map capacities without resurrecting Pack");
  for(int i=0;i<64;++i)biome_domain.BiomeAlias(escaped,candidates);
  Check(biome_domain.Catalogs().known_storage_bytes==biome_census.known_storage_bytes,"escaped registry aliases deduplicate control/payload");
  CatalogRuntimeDomain unknown;unknown.BiomeAlias(escaped,{});Check(!unknown.Supported() && unknown.unknown_owners==1,"unknown aliased owner rejected instead of counted as zero");
  {
    const BiomeKey detached=name;BiomeKeyRef invalid(std::shared_ptr<const BiomeKey>(old_registry.lock(),&detached));
    CatalogRuntimeDomain mismatch;mismatch.BiomeAlias(invalid,candidates);Check(!mismatch.Supported(),"matching shared control with detached key address rejected");
  }
  const auto builtin=BiomeKeyRefForId(BiomeId::Plains);CatalogRuntimeDomain builtin_domain;
  builtin_domain.BiomeAlias(builtin,{},std::vector<const BiomeKey *>{&builtin.Get()});
  Check(builtin_domain.Supported() && builtin_domain.builtin_aliases==1 && builtin_domain.Catalogs().shared_owners==0,"actual fixed builtin key is validated nonowning storage");
  {
    const BiomeKey detached=builtin.Get();BiomeKeyRef borrowed(std::shared_ptr<const BiomeKey>(std::shared_ptr<const BiomeKey>{},&detached));
    CatalogRuntimeDomain unowned;unowned.BiomeAlias(borrowed,{},std::vector<const BiomeKey *>{&builtin.Get()});
    Check(!unowned.Supported(),"unrecognized unowned alias rejected even with matching builtin text");
  }
  std::thread final_key([key=std::move(escaped)]()mutable{key=BiomeKeyRef{};});final_key.join();
  Check(old_registry.expired(),"last cross-thread key releases registry despite live weak inspectors/candidates");

  UJobThreadPool one(1,"CatalogDomainOne"),three(3,"CatalogDomainThree");
  CatalogRuntimeDomain pools;pools.Pool("test-one",one,1);pools.Pool("test-three",three,3);pools.Pool("test-one",one,1);
  Check(pools.Supported() && pools.pools.size()==2 && pools.workers==4 && pools.CallingAndPoolThreadUpper()==5,"actual independent pools counted once with conservative calling-thread bound");
  int detached_pool{},overflow_a{},overflow_b{};
  CatalogRuntimeDomain detached;detached.PoolSnapshot("detached",&detached_pool,{0,1,0},4);Check(!detached.Supported(),"detached active worker outside vector cannot masquerade as zero threads");
  CatalogRuntimeDomain overflow;overflow.PoolSnapshot("a",&overflow_a,{0,0,SIZE_MAX},SIZE_MAX);overflow.PoolSnapshot("b",&overflow_b,{0,0,1},1);Check(!overflow.Supported() && overflow.overflow,"thread arithmetic overflow rejected");
  return {{"schema","catalog-runtime-domain-unit.v1"},{"status","PASS"},{"distinct_storages",2},{"distinct_catalogs",2},{"resource_union_known_bytes",union_census.known_storage_bytes},{"alias64_deduplicated",true},{"old_pack_expired_registry_retained",true},{"escaped_registry_known_bytes",biome_census.known_storage_bytes},{"key_inline_bytes",sizeof(BiomeKeyRef)},{"unknown_owner_rejected",true},{"detached_key_rejected",true},{"builtin_owner_checked",true},{"unrecognized_unowned_key_rejected",true},{"registry_final_payloads",0},{"actual_pools",pools.pools.size()},{"actual_workers",pools.workers},{"calling_and_pool_thread_upper",pools.CallingAndPoolThreadUpper()},{"detached_pool_rejected",true},{"overflow_rejected",true}};
}
}
int main(int argc,char **argv)
{
  if(argc==3&&std::string_view(argv[1])=="--generation-scheduler-source")
    return cutum::GenerationSchedulerSourceProbe::Run(argv[2]);
  if (argc == 3 && std::string_view(argv[1]) == "--generation-buffer-ownership")
  {
    const auto result = CatalogWorkerRetirementProbe::GenerationBufferOwnership();
    std::ofstream out(argv[2]);
    out << result.dump(2) << '\n';
    std::cout << result.dump() << std::endl;
    return out ? 0 : 1;
  }
  if (argc == 3 && std::string(argv[1]) == "--resident-generation-progress")
  {
    const auto result = CatalogWorkerRetirementProbe::ResidentGenerationProgress();
    std::ofstream out(argv[2]);
    out << result.dump(2) << '\n';
    std::cout << result.dump() << std::endl;
    return out && result["status"] == "PASS" ? 0 : 1;
  }
  if(argc==3 && std::string(argv[1])=="--producer-retirement"){
    try {
      auto result=RunGenerationProducerRetirementProbe();size_t failures=0;bool complete=false;
      for(size_t prefix=0;prefix<16;++prefix){
        allocation_probe::attempts=0;allocation_probe::admitted_before_refusal=prefix;allocation_probe::refuse=true;
        try { UJobThreadPool candidate(4,"ConstructorRetry");allocation_probe::refuse=false;complete=true; }
        catch(const std::bad_alloc &){allocation_probe::refuse=false;++failures;}
        if(complete)break;
      }
      allocation_probe::admitted_before_refusal=0;
      if(!complete || failures<5)throw std::runtime_error("partial pool construction refusal coverage");
      result["constructor_refusal_prefixes"]=failures;result["constructor_exact_retry"]=complete;
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';std::cout<<result.dump()<<std::endl;return out?0:1;
    }catch(const std::exception &e){allocation_probe::refuse=false;allocation_probe::admitted_before_refusal=0;std::cerr<<e.what()<<std::endl;return 1;}
  }
  if(argc==3 && std::string(argv[1])=="--returned-controls"){
    try {
      auto result=RunAllocatorReturnedControlsProbe({
        [](){allocation_probe::measured_requests=allocation_probe::measured_bytes=0;allocation_probe::measure=true;},
        [](){allocation_probe::measure=false;return std::pair<size_t,size_t>{allocation_probe::measured_requests,allocation_probe::measured_bytes};}});
      result["generation_control_lifetime"]=CatalogWorkerRetirementProbe::GenerationControlLifetime();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';std::cout<<result.dump()<<std::endl;return out&&result["status"]=="PASS"?0:1;
    }catch(const std::exception &e){std::cerr<<e.what()<<std::endl;return 1;}
  }
  if(argc==3 && (std::string_view(argv[1])=="--allocator-workers" || std::string_view(argv[1])=="--worker-storage")){
    try {
      const AllocatorProbeRefusal probe{[](bool enabled){if(enabled)allocation_probe::attempts=0;allocation_probe::refuse=enabled;},[](){return allocation_probe::attempts;}};
      const auto result=std::string_view(argv[1])=="--worker-storage" ?
          CatalogWorkerRetirementProbe::WorkerStorage(probe) : RunAllocatorWorkerThreadProbe(probe,true);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';std::cout<<result.dump()<<std::endl;return out&&result["status"]=="PASS"?0:1;
    }catch(const std::exception &e){std::cerr<<e.what()<<std::endl;return 1;}
  }
  if(argc==3 && std::string(argv[1])=="--allocator-graph"){
    Json result;
    try { result=RunAllocatorOwnerGraphProbe(); }
    catch (const std::exception &error) {
      result={{"schema","allocator-owner-graph.v1"},{"status","FAIL"},{"error",error.what()}};
    }
    std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';std::cout<<result.dump()<<std::endl;
    return out&&result["status"]=="PASS"?0:1;
  }
  if(argc==3 && (std::string(argv[1])=="--control-refusal" || std::string(argv[1])=="--control-refusal-baseline")){
    const auto result=CatalogWorkerRetirementProbe::ControlRefusal(std::string(argv[1])=="--control-refusal-baseline");
    std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';std::cout<<result.dump()<<std::endl;
    return out && result["status"]!="FAIL"?0:1;
  }
  if(argc==3 && std::string(argv[1])=="--queued-versions"){
    const auto result=TestQueuedVersions(argv[2]);catalog_queue_test::WriteReport(argv[2],result);return 0;
  }
  if(argc==3 && std::string(argv[1])=="--cooperative-owners"){
    const auto result=TestCatalogCooperativeOwners();catalog_queue_test::WriteReport(argv[2],result);return 0;
  }
  if(argc==3 && std::string(argv[1])=="--runtime-domain"){
    const auto result=RuntimeDomain();std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';Check(bool(out),"runtime domain receipt write");std::cout<<result.dump()<<std::endl;return 0;
  }
  const bool baseline=argc>1 && std::string(argv[1])=="--baseline";
  const auto output=fs::path(argc>(baseline?2:1)?argv[baseline?2:1]:"catalog-worker-retirement.json");
  const auto root=fs::absolute(output.parent_path()/"catalog-worker-retirement-fixture");
  fs::create_directories(root/"objects");
  Write(root/"objects"/"probe.json",R"({"blocks":[{"dx":1,"dy":2,"dz":3,"type":"stone"}]})");
  Json result={{"schema","catalog-worker-retirement.v1"},{"mode",baseline?"baseline":"acceptance"},{"scenarios",Json::array()}};
  result["scenarios"].push_back(Scenario(root,1,baseline,false,false));
  if(!baseline){result["scenarios"].push_back(Scenario(root,3,false,true,false));result["scenarios"].push_back(Scenario(root,5,false,false,true));result["explicit_owners"]=ExplicitOwners(root);}
  result["status"]="PASS";
  std::ofstream out(output);out<<result.dump(2)<<'\n';Check(bool(out),"receipt write");std::cout<<result.dump()<<std::endl;return 0;
}
