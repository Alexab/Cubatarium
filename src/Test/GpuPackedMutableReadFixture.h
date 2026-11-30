#pragma once

#include "Blocks/BlockRegistry.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Test/GpuPackedKickStorageFixture.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/LightCalculationSettlement.h"

namespace cutum
{
struct GpuPackedMutableReadTestAccess
{
  static bool AllMutable(const UGpuMeshPipeline &pipeline)
  {
    return std::all_of(std::begin(pipeline.ReadbackMapped), std::end(pipeline.ReadbackMapped),
                       [](const void *mapped) { return !mapped; });
  }
  static GLuint EmitProgram(const UGpuMeshPipeline &pipeline) { return pipeline.EmitState.PackedEmitProgram; }
  static const auto &Quads(const UGpuMeshPipeline &pipeline) { return pipeline.ScratchQuads; }
};

namespace gpu_packed_mutable_read_fixture
{
using namespace gpu_packed_kick_fixture;
using MutableAccess = GpuPackedMutableReadTestAccess;
enum class Case
{
  Positive, CounterMapNull, CounterUnmapFalse, QuadMapNull, QuadUnmapFalse,
  QuadMapReadError, QuadUnmapReadError, NoCounterFences, NoCounterFencesReadError,
  NoFinalFence, InlineNoFinalFence
};

class Driver
{
public:
  Driver()
  {
    Active = this;
    __glewMapBufferRange = Map;
    __glewUnmapBuffer = Unmap;
    __glewGetBufferSubData = Read;
    __glewFenceSync = Fence;
    __glewDispatchCompute = Dispatch;
    __glewClientWaitSync = Wait;
  }
  ~Driver()
  {
    __glewMapBufferRange = OriginalMap;
    __glewUnmapBuffer = OriginalUnmap;
    __glewGetBufferSubData = OriginalRead;
    __glewFenceSync = OriginalFence;
    __glewDispatchCompute = OriginalDispatch;
    __glewClientWaitSync = OriginalWait;
    Active = nullptr;
  }
  void Begin(Case mode, GLuint emit_program)
  {
    Mode = mode; EmitProgram = emit_program;
    fences = emits = counter_maps = quad_maps = actual_unmaps = direct_reads = bad_reads = declined_fences = 0;
    LastCounter = false;
    staging = {};
    original_fences = {};
    staging_count = readback_count = 0;
    readback_index = -1;
    readback_generation = 0;
  }
  void ObserveKick(const UGpuMeshPipeline &pipeline) { ObservedPipeline = &pipeline; }

  Case Mode{Case::Positive};
  unsigned persistent_declines{}, fences{}, emits{}, counter_maps{}, quad_maps{},
           actual_unmaps{}, direct_reads{}, bad_reads{}, declined_fences{};
  GpuStagingSlotKey staging;
  std::array<GLsync, 3> original_fences{};
  size_t staging_count{}, readback_count{};
  int readback_index{-1};
  uint64_t readback_generation{};
private:
  PFNGLMAPBUFFERRANGEPROC OriginalMap = __glewMapBufferRange;
  PFNGLUNMAPBUFFERPROC OriginalUnmap = __glewUnmapBuffer;
  PFNGLGETBUFFERSUBDATAPROC OriginalRead = __glewGetBufferSubData;
  PFNGLFENCESYNCPROC OriginalFence = __glewFenceSync;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLCLIENTWAITSYNCPROC OriginalWait = __glewClientWaitSync;
  static inline Driver *Active{};
  const UGpuMeshPipeline *ObservedPipeline{};
  GLuint EmitProgram{};
  bool LastCounter{};
  static void *GLAPIENTRY Map(GLenum target, GLintptr offset, GLsizeiptr bytes, GLbitfield flags)
  {
    auto &d = *Active;
    if (flags & GL_MAP_PERSISTENT_BIT)
    {
      ++d.persistent_declines;
      return nullptr;
    }
    if (target == GL_COPY_WRITE_BUFFER)
    {
      d.LastCounter = offset == 0 && bytes == 16;
      if (d.LastCounter)
      {
        ++d.counter_maps;
        if (d.Mode == Case::CounterMapNull)
          return nullptr;
      }
      else
      {
        ++d.quad_maps;
        if (d.Mode == Case::QuadMapNull || d.Mode == Case::QuadMapReadError)
          return nullptr;
      }
    }
    return d.OriginalMap(target, offset, bytes, flags);
  }
  static GLboolean GLAPIENTRY Unmap(GLenum target)
  {
    auto &d = *Active;
    const auto actual = d.OriginalUnmap(target);
    ++d.actual_unmaps;
    if (target == GL_COPY_WRITE_BUFFER &&
        ((d.LastCounter && d.Mode == Case::CounterUnmapFalse) ||
         (!d.LastCounter && (d.Mode == Case::QuadUnmapFalse || d.Mode == Case::QuadUnmapReadError))))
      return GL_FALSE;
    return actual;
  }
  static void GLAPIENTRY Read(GLenum target, GLintptr offset, GLsizeiptr bytes, void *out)
  {
    auto &d = *Active;
    if (target == GL_SHADER_STORAGE_BUFFER)
    {
      ++d.direct_reads;
      if (d.Mode == Case::QuadMapReadError || d.Mode == Case::QuadUnmapReadError ||
          d.Mode == Case::NoCounterFencesReadError)
      {
        ++d.bad_reads;
        d.OriginalRead(target, -1, bytes, out); // Actual GL_INVALID_VALUE, no fabricated result.
        return;
      }
    }
    d.OriginalRead(target, offset, bytes, out);
  }
  static GLsync GLAPIENTRY Fence(GLenum condition, GLbitfield flags)
  {
    auto &d = *Active;
    const auto request = ++d.fences;
    if (request == 1 && d.ObservedPipeline)
    {
      const auto &allocator = d.ObservedPipeline->GetAllocator();
      for (uint32_t index = 0; index < allocator.GetMaxSlots(); ++index)
      {
        const auto key = allocator.CaptureStagingSlotKey(static_cast<int>(index));
        if (key.IsValid())
        {
          ++d.staging_count;
          d.staging = key;
        }
      }
      const auto ring = Access::Ring(*d.ObservedPipeline);
      for (size_t index = 0; index < ring.first.size(); ++index)
        if (ring.first[index])
        {
          ++d.readback_count;
          d.readback_index = static_cast<int>(index);
          d.readback_generation = ring.second[index];
        }
    }
    if (((d.Mode == Case::NoCounterFences || d.Mode == Case::NoCounterFencesReadError) && request <= 2) ||
        (d.Mode == Case::NoFinalFence && request == 2) ||
        (d.Mode == Case::InlineNoFinalFence && (request == 1 || request == 3)))
    {
      ++d.declined_fences;
      return nullptr;
    }
    const auto fence = d.OriginalFence(condition, flags);
    if (request <= d.original_fences.size())
      d.original_fences[request - 1] = fence;
    return fence;
  }
  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    auto &d = *Active;
    GLint program{};
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    if (GLuint(program) == d.EmitProgram)
      ++d.emits;
    d.OriginalDispatch(x, y, z);
  }
  static GLenum GLAPIENTRY Wait(GLsync sync, GLbitfield flags, GLuint64 timeout)
  {
    glFinish();
    return Active->OriginalWait(sync, flags, timeout);
  }
};

inline void Run(Check expect, UBlockRegistry &registry)
{
  Driver driver;
  UGpuMeshPipeline pipeline;
  expect(pipeline.Init(UGpuMeshPipeline::kReadbackRing + 2) && MutableAccess::AllMutable(pipeline),
         "all eight readback slots use actual mutable storage after persistent-map refusal");
  const unsigned persistent_declines = driver.persistent_declines;
  auto &allocator = pipeline.GetAllocator();
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto original = MakeSolidSnapshot(kPreviousShell, 0, 15);
  const auto replacement = MakeSolidSnapshot(kReplacementShell, 0, 12);
  driver.Begin(Case::Positive, MutableAccess::EmitProgram(pipeline));
  GpuMeshProcessResult prior;
  expect(pipeline.ProcessSnapshot(original, registry, prior) && prior.quadCount == kFaceCount,
         "actual mutable readback publishes the six-face predecessor");
  allocator.BindCommittedSlot(original.coord, prior.slotIndex);
  const auto old_faces = ReadFaces(allocator, prior.slotIndex);
  const auto prior_generation = allocator.GetSlot(original.coord)->generation;
  const auto check_old = [&] {
    const auto faces = ReadFaces(allocator, prior.slotIndex);
    expect(allocator.GetSlot(original.coord)->generation == prior_generation &&
               std::memcmp(old_faces.data(), faces.data(), sizeof(faces)) == 0,
           "each read refusal leaves the committed predecessor bytes and generation intact");
  };
  unsigned terminals{}, positives{}, exact_fallbacks{};
  for (const auto mode : {Case::Positive, Case::CounterMapNull, Case::CounterUnmapFalse,
                         Case::QuadMapNull, Case::QuadUnmapFalse, Case::QuadMapReadError,
                         Case::QuadUnmapReadError, Case::NoCounterFences,
                         Case::NoCounterFencesReadError, Case::NoFinalFence, Case::InlineNoFinalFence})
  {
    driver.Begin(mode, MutableAccess::EmitProgram(pipeline));
    const auto key = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    Ticket ticket;
    const bool kicked = pipeline.KickComputePasses(replacement, registry, replacement.coord,
                                                  key.Index(), ticket, catalog.get());
    auto status = kicked ? Status::Ready : Status::Failed;
    if (kicked && ticket.awaitingCounters)
      status = pipeline.TryCompleteCountersAndEmit(ticket, registry, 0);
    uint32_t count{};
    bool dark{}, lit{};
    std::vector<GpuBlockDrawRange> ranges;
    if (status == Status::Ready)
      status = pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark, &lit, 0);
    const bool positive = mode == Case::Positive || mode == Case::QuadMapNull ||
                          mode == Case::QuadUnmapFalse || mode == Case::NoCounterFences;
    if (positive)
    {
      ++positives;
      expect(status == Status::Ready && count == kFaceCount && ranges.size() == 1 &&
                 ranges[0].blockId == kReplacementShell && ranges[0].quadOffset == 0 &&
                 ranges[0].quadCount == kFaceCount && !dark && lit,
             "mutable readback or a checked ordered fallback returns the exact current material");
      const auto faces = ReadFaces(allocator, key.Index());
      const auto &scratch = MutableAccess::Quads(pipeline);
      expect(scratch.size() == kFaceCount && std::memcmp(scratch.data(), faces.data(), sizeof(faces)) == 0,
             "the consumed host quads are byte-exact current staging SSBO data");
      unsigned mask{};
      for (const auto &q : scratch)
      {
        expect(q.BlockType() == 1 && q.SkyLight() == 12 && q.BlockLight() == 3 &&
                   q.W() == CHUNK_SIZE && q.H() == CHUNK_SIZE, "current authored face encoding is intact");
        mask |= 1u << q.Face();
      }
      expect(mask == 63 && !pipeline.OwnsReadbackSlot(ticket), "success releases its own readback lease");
      if (mode == Case::QuadMapNull || mode == Case::QuadUnmapFalse)
      {
        ++exact_fallbacks;
        expect(driver.direct_reads == 1, "invalid quad mapping uses one actual direct staging read");
      }
      if (mode == Case::NoCounterFences)
        expect(driver.declined_fences == 2 && driver.direct_reads == 1 && driver.emits == 1,
               "two missing counter fences use ordered current counters before one real emit");
    }
    else
    {
      ++terminals;
      expect(status == Status::Failed && ranges.empty() && count == 0,
             "an invalid read or missing final fence cannot produce a mesh result");
      if (mode == Case::CounterMapNull || mode == Case::CounterUnmapFalse ||
          mode == Case::NoCounterFencesReadError)
        expect(driver.emits == 0, "invalid counters never authorize packed emit or a false empty result");
      if (mode == Case::NoFinalFence || mode == Case::InlineNoFinalFence)
        expect(driver.quad_maps == 0 && driver.direct_reads == 0 && driver.emits == 1,
               "missing final quad fence is terminal before an unsynchronized host read");
      if (mode == Case::QuadMapReadError || mode == Case::QuadUnmapReadError ||
          mode == Case::NoCounterFencesReadError)
        expect(driver.bad_reads == 1, "an actual invalid-offset GL read is rejected at its boundary");
    }
    if (ticket.fence) { glDeleteSync(ticket.fence); ticket.fence = nullptr; }
    pipeline.ReleaseReadbackSlot(ticket);
    expect(allocator.ReleaseStagingSlot(key) && !allocator.ReleaseStagingSlot(key) &&
               !pipeline.OwnsReadbackSlot(ticket), "caller retires exactly its own candidate once");
    check_old();
    expect(glGetError() == GL_NO_ERROR, "checked read consumes its own error without stale result reuse");
    std::cout << "mutable_read case=" << int(mode) << " terminal=" << !positive
              << " emit=" << driver.emits << " direct=" << driver.direct_reads
              << " maps=" << driver.counter_maps << '/' << driver.quad_maps
              << " unmaps=" << driver.actual_unmaps << " fences_declined=" << driver.declined_fences << '\n';
  }
  driver.Begin(Case::Positive, MutableAccess::EmitProgram(pipeline));
  std::array<Ticket, UGpuMeshPipeline::kReadbackRing> reuse;
  std::array<bool, UGpuMeshPipeline::kReadbackRing> seen{};
  for (auto &ticket : reuse)
  {
    const int index = allocator.AllocateStagingSlot(false);
    expect(pipeline.KickComputePasses(replacement, registry, replacement.coord, index, ticket, catalog.get()) &&
               pipeline.OwnsReadbackSlot(ticket), "all eight leases admit genuine work again");
    seen[ticket.pboIndex] = true;
  }
  expect(!pipeline.HasFreeReadbackSlot() && std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }),
         "all eight mutable PBO generations are simultaneously reusable");
  for (auto &ticket : reuse)
  {
    expect(pipeline.TryCompleteCountersAndEmit(ticket, registry, 0) == Status::Ready, "reused lease emits");
    uint32_t count{}; bool dark{}, lit{}; std::vector<GpuBlockDrawRange> ranges;
    expect(pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark, &lit, 0) == Status::Ready &&
               count == kFaceCount && ranges.size() == 1 && ranges[0].blockId == kReplacementShell,
           "every reused mutable lease returns the exact current material");
    expect(allocator.ReleaseStagingSlot(ticket.slotKey), "each reused staging key retires once");
  }
  check_old();
  expect(pipeline.HasFreeReadbackSlot() && MutableAccess::AllMutable(pipeline) && glGetError() == GL_NO_ERROR,
         "all terminal and successful reads leave reusable mutable storage");
  std::cout << "gpu_packed_mutable_read_driver_test: PASS cases=11 positive=" << positives
            << " terminal=" << terminals << " exact_quad_fallbacks=" << exact_fallbacks
            << " persistent_declines=" << persistent_declines << " reused=8\n";
}

template <class CacheAccess>
void RunCacheControls(Check expect, UBlockRegistry &registry,
                      const UBlockDefinitionStorage *definitions, RenderSettings settings)
{
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Full;
  auto &credits = UPipelineAdmission::Get();
  // The physical solver requires a catalog entry for every occupied cell.
  const BlockId stone = registry.GetIdByTypeName("stone");
  expect(stone != BLOCK_AIR, "the real relight input uses a registered opaque material");
  for (const auto mode : {Case::CounterUnmapFalse, Case::NoFinalFence,
                         Case::InlineNoFinalFence, Case::QuadMapReadError})
  {
    const glm::ivec3 coord(static_cast<int>(mode), 0, 0);
    const auto cell = coord * CHUNK_SIZE + glm::ivec3(8);
    const auto replacement_cell = cell + glm::ivec3(1, 0, 0);
    const auto result_base = credits.ResultPendingBytes();
    const auto gpu_base = credits.GpuPendingBytes();
    Driver driver;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Full));
    world.SetBlock(cell, stone);
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    UGpuGreedyMesher backend;
    SectionRenderLightBindings resources;
    UChunkMeshCache cache;
    cache.SetMesherBackend(&backend);
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(coord, 4, 1);
    CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + 2);
    auto &pipeline = *cache.GetGpuMeshPipeline();
    auto &allocator = pipeline.GetAllocator();
    const auto emit_program = MutableAccess::EmitProgram(pipeline);
    auto &store = cache.GetCaptureStore();
    auto &demand = cache.GetRenderDemandStore();
    expect(MutableAccess::AllMutable(pipeline) &&
               resources.BeginWorld(store.WorldEpoch(),
                                    world.CaptureGeometryRenderInputs(coord, catalog).world_geometry_identity,
                                    4, 4u * SectionLightVolume::CellCount, 4),
           "the real cache owns mutable readback and a current physical light binding table");
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const auto &geometry, const auto &light) {
          return resources.Prepare(epoch, geometry, light);
        });
    const auto settle_light = [&](uint64_t revision) {
      const auto epoch = store.WorldEpoch();
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto light = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      expect(light.unknown_input_chunks == 0 && light.inputs_complete &&
                 light.chunks.size() == 1 && light.chunks[0].padded_light,
             "the actual light producer computes complete physical input");
      auto &manager = world.GetChunkManager();
      manager.ReplaceComputedSectionLightVolume(coord, *light.chunks[0].padded_light, true, true);
      expect(world.RecordLightCalculation(light, catalog) == 1,
             "the world issues the matching physical light certificate");
      const auto *chunk = manager.GetChunk(coord);
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    };
    const auto admit_packed = [&] {
      cache.MarkDirtyPriority(coord);
      const auto revision = cache.GetChunkMeshRevision(coord);
      settle_light(revision);
      auto snapshot = CacheAccess::CaptureForSchedule(cache, world, coord, revision);
      expect(snapshot && CacheAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(*snapshot), registry) &&
                 cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "the real worker accepts the authored input and produces a packed request");
      const auto ready = cache.InspectPublicationStorage({});
      expect(ready.completed_results == 1 && ready.completed_gpu_snapshots == 1,
             "the worker result owns a deferred snapshot");
      cache.DrainAsyncMeshResults(world, registry, 1);
      expect(cache.GetPendingGpuAppliesCount() == 1 && credits.GpuPendingBytes() > gpu_base &&
                 credits.ResultPendingBytes() > result_base,
             "the actual cache moves both credits into the pending packed owner");
    };
    const auto drain_packed = [&] {
      for (int pass = 0; pass < 8 && cache.GetPendingGpuAppliesCount(); ++pass)
        CacheAccess::DrainPacked(cache, world, registry);
    };
    driver.Begin(Case::Positive, emit_program);
    admit_packed();
    drain_packed();
    const auto *prior = allocator.GetSlot(coord);
    const auto publish = cache.GetPublishCount(coord);
    expect(prior && prior->QuadCount == kFaceCount && publish == 1 &&
               cache.GetPendingGpuAppliesCount() == 0 && cache.HasLiveGpuDraw(coord) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) &&
               credits.GpuPendingBytes() == gpu_base && credits.ResultPendingBytes() == result_base,
           "a current six-face packed draw precedes the faulted candidate");
    const auto prior_generation = prior->generation;
    const auto prior_index = static_cast<int>(prior->OffsetQuads / UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
    const auto prior_faces = ReadFaces(allocator, prior_index);
    const auto prior_content = cache.GetDrawnCenterContentRev(coord);
    const auto free_slots = allocator.GetFreeSlotCount();
    world.SetBlock(replacement_cell, stone);
    world.SetBlock(cell, BLOCK_AIR);
    admit_packed();
    const auto &queued = CacheAccess::PackedRangePending(cache);
    const auto failed_job = queued.stageTrace.job_id;
    const auto failed_revision = queued.sourceRevision;
    expect(failed_job && queued.resultCredit && queued.resultCredit->Held() &&
               queued.gpuCredit && queued.gpuCredit->Held() &&
               CacheAccess::TracksSource(cache, coord, failed_revision) &&
               store.TryGet(world, coord, failed_revision),
           "the pending candidate owns the exact job, both credits and a retained capture");
    driver.Begin(mode, emit_program);
    driver.ObserveKick(pipeline);
    drain_packed();
    const auto failed_staging_generation = driver.staging.Generation();
    const auto ring = Access::Ring(pipeline);
    expect(driver.staging_count == 1 && driver.readback_count == 1 && driver.readback_index >= 0 &&
               driver.readback_generation > 0 && failed_staging_generation != prior_generation &&
               !ring.first[driver.readback_index] && ring.second[driver.readback_index] == driver.readback_generation &&
               std::none_of(ring.first.begin(), ring.first.end(), [](bool leased) { return leased; }) &&
               allocator.GetFreeSlotCount() == free_slots && !allocator.OwnsStagingSlot(driver.staging) &&
               !allocator.ReleaseStagingSlot(driver.staging),
           "the cache retires the exact candidate staging and readback generations after the real kick");
    expect(std::all_of(driver.original_fences.begin(), driver.original_fences.end(),
                       [](GLsync sync) { return !sync || glIsSync(sync) == GL_FALSE; }) &&
               driver.counter_maps == 1 && driver.actual_unmaps == 1,
           "terminal paths consume one mutable counter map and retire every actual fence");
    if (mode == Case::CounterUnmapFalse)
      expect(driver.fences == 1 && driver.emits == 0 && driver.quad_maps == 0 && driver.direct_reads == 0,
             "an invalid counter unmap stops before packed emission");
    else if (mode == Case::QuadMapReadError)
      expect(driver.fences == 2 && driver.emits == 1 && driver.quad_maps == 1 &&
                 driver.direct_reads == 1 && driver.bad_reads == 1,
             "the real cache rejects the invalid-offset direct quad fallback");
    else
    {
      const bool inline_fallback = mode == Case::InlineNoFinalFence;
      expect(driver.fences == (inline_fallback ? 3u : 2u) &&
                 driver.declined_fences == (inline_fallback ? 2u : 1u) &&
                 driver.emits == 1 && driver.quad_maps == 0 && driver.direct_reads == 0,
             "the missing final fence is terminal in the selected async or inline path");
    }
    const auto after = ReadFaces(allocator, prior_index);
    const auto *unpaid = demand.Find(coord);
    expect(cache.GetPendingGpuAppliesCount() == 0 && !CacheAccess::HasHeldPackedDelivery(cache) &&
               !CacheAccess::TracksSource(cache, coord, failed_revision) &&
               !cache.IsGpuExtractInFlight(coord) && !cache.HasInflightMeshBuild(coord) &&
               CacheAccess::HasCpuRecovery(cache, coord) && cache.IsChunkMeshDirty(coord) &&
               !store.TryGet(world, coord, failed_revision) && unpaid &&
               unpaid->desired_geom_rev > unpaid->published_geom_rev &&
               cache.GetPublishCount(coord) == publish && cache.GetDrawnCenterContentRev(coord) == prior_content &&
               prior == allocator.GetSlot(coord) && prior->still_live_draw && prior->generation == prior_generation &&
               std::memcmp(after.data(), prior_faces.data(), sizeof(after)) == 0 &&
               credits.GpuPendingBytes() == gpu_base && credits.ResultPendingBytes() == result_base &&
               glGetError() == GL_NO_ERROR,
           "the failed job releases credits and leaves current mesh debt plus the exact previous draw");

    driver.Begin(Case::Positive, emit_program);
    expect(CacheAccess::CaptureForSchedule(cache, world, coord, failed_revision) &&
               cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "ordinary dirty recovery recaptures and admits a fresh CPU job");
    const auto completed = cache.InspectPublicationStorage({});
    expect(completed.completed_results == 1 && completed.completed_gpu_snapshots == 0,
           "the terminal packed retry routes through the ordinary CPU worker");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (cache.IsGeometryAwaitingLight(coord))
    {
      const auto *chunk = world.GetChunkManager().GetChunk(coord);
      const auto geometry = world.CaptureGeometryRenderInputs(coord, catalog);
      const auto light = world.CaptureRenderLightSnapshot(coord);
      const auto *record = demand.Find(coord);
      const bool settled = LightSettlementMatchesCurrentCalculation(
          record, chunk, store.WorldEpoch(), world, catalog);
      const auto *held_vertices = CacheAccess::AwaitingLightVertices(cache, coord);
      expect(cache.GetGeometryAwaitingLightCount() == 1 && held_vertices &&
                 credits.ResultPendingBytes() > result_base && credits.GpuPendingBytes() == gpu_base &&
                 cache.GetPublishCount(coord) == publish && allocator.GetSlot(coord) == prior &&
                 cache.GetDrawnCenterContentRev(coord) == prior_content,
             "the new CPU result retains its ownership and the old draw until a current field is admitted");
      std::cout << "mutable_read_cache_light_wait case=" << int(mode)
                << " recorded_output=" << world.HasRecordedLightSamplingOutput(coord)
                << " physical_complete=" << world.HasCompleteLightSamplingCalculation(coord, catalog)
                << " render_snapshot=" << bool(light)
                << " field_geometry_current=" << (light && light->MatchesGeometry(geometry))
                << " own_settlement=" << LightSettlementMatchesCurrentChunk(record, chunk, store.WorldEpoch())
                << " full_settlement=" << settled
                << " world_block_revision=" << chunk->GetBlockIdRevision()
                << " settled_block_revision=" << (record ? record->settled_block_id_rev : 0) << '\n';
      settle_light(failed_revision);
      const auto completed_light = world.CaptureRenderLightSnapshot(coord);
      expect(world.HasRecordedLightSamplingOutput(coord) && completed_light &&
                 completed_light->MatchesGeometry(geometry) &&
                 LightSettlementMatchesCurrentCalculation(demand.Find(coord), chunk, store.WorldEpoch(), world, catalog),
             "the relight completion carries the current two-domain padded field and exact settlement");
      expect(cache.NotifyGeometryLightReady(coord) &&
                 CacheAccess::AwaitingLightVertices(cache, coord) == held_vertices,
             "the normal field completion hint identifies the same retained CPU geometry");
      expect(cache.DrainPendingGpuMeshes(world, registry, 1, 0.0) == 1 &&
                 cache.GetGeometryAwaitingLightCount() == 0,
             "the public drain pairs the retained CPU result with the current field exactly once");
    }
    const auto *batches = cache.DebugGetChunkBatches(coord);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto *batch = batches && !batches->empty() ? &batches->front() : nullptr;
    const auto publish_count = cache.GetPublishCount(coord);
    const bool current = cache.IsPublishedMeshCurrentForInputs(coord, world);
    const bool live_gpu = cache.HasLiveGpuDraw(coord);
    const auto *slot = allocator.GetSlot(coord);
    const auto drawn_content = cache.GetDrawnCenterContentRev(coord);
    const auto world_content = chunk->GetContentRevision();
    const bool dirty = cache.IsChunkMeshDirty(coord);
    const auto gpu_pending = cache.GetPendingGpuAppliesCount();
    const auto batch_count = batches ? batches->size() : 0;
    const auto material = batch ? batch->blockId : BLOCK_AIR;
    const auto vertex_count = batch ? batch->vertices.size() : 0;
    const auto index_count = batch ? batch->indices.size() : 0;
    const bool binding = batch && batch->renderLightBinding;
    const bool resident = binding && resources.IsResident(batch->renderLightBinding);
    const auto gpu_bytes = credits.GpuPendingBytes();
    const auto result_bytes = credits.ResultPendingBytes();
    const bool published_once = publish_count == publish + 1;
    const bool draw_replaced = current && !live_gpu && !slot && drawn_content == world_content;
    const bool debt_retired = !dirty && gpu_pending == 0;
    const bool batch_exact = batch_count == 1 && material == stone &&
        vertex_count == kFaceCount * 4 && index_count == kFaceCount * 6;
    const bool gpu_unused = driver.fences == 0 && driver.emits == 0;
    const bool credits_released = gpu_bytes == gpu_base && result_bytes == result_base;
    if (!(published_once && draw_replaced && debt_retired && batch_exact && resident &&
          gpu_unused && credits_released))
    {
      const auto after_cpu = cache.InspectPublicationStorage({});
      const auto *target = demand.Find(coord);
      std::cerr << "mutable_read_cache_cpu case=" << int(mode)
                << " publish=" << publish_count << " expected=" << publish + 1 << " current=" << current
                << " live_gpu=" << live_gpu << " bound_slot=" << bool(slot)
                << " drawn_content=" << drawn_content << " world_content=" << world_content
                << " dirty=" << dirty << " pending_gpu=" << gpu_pending
                << " batches=" << batch_count << " material=" << material << " expected_material=" << stone
                << " vertices=" << vertex_count << " indices=" << index_count
                << " binding=" << binding << " resident=" << resident
                << " fences=" << driver.fences << " emits=" << driver.emits
                << " gpu_bytes=" << gpu_bytes << '/' << gpu_base
                << " result_bytes=" << result_bytes << '/' << result_base
                << " completed=" << after_cpu.completed_results << " returned=" << after_cpu.returned
                << " awaiting=" << after_cpu.awaiting << " notices=" << after_cpu.pending_publication_notices
                << " mesh_revision=" << cache.GetChunkMeshRevision(coord)
                << " demand_desired=" << (target ? target->desired_geom_rev : 0)
                << " demand_published=" << (target ? target->published_geom_rev : 0)
                << " light_field_revision=" << chunk->GetLightFieldRevision()
                << " settled_light_revision=" << (target ? target->settled_light_rev : 0) << '\n';
      for (size_t index = 0; index < 24; ++index)
      {
        JobStageSpan span;
        if (!UJobStageTrace::Get(index, span))
          break;
        if (span.cx == coord.x && span.cy == coord.y && span.cz == coord.z && span.job_id >= failed_job)
          std::cerr << "mutable_read_cache_stage job=" << span.job_id
                    << " stage=" << UJobStageTrace::StageName(span.stage)
                    << " reason=" << UJobStageTrace::TerminalReasonName(span.terminal_reason)
                    << " source_revision=" << span.source_geom_rev
                    << " published_revision=" << span.published_geom_rev << '\n';
      }
    }
    expect(published_once, "one fresh CPU publication increments the count once");
    expect(draw_replaced, "the CPU publication replaces the packed draw with current geometry");
    expect(debt_retired, "the completed CPU publication clears the mesh debt");
    expect(batch_exact, "the CPU publication contains the authored material and six faces");
    expect(resident, "the CPU replacement owns a resident physical light binding");
    expect(gpu_unused && credits_released, "CPU recovery avoids another packed kick and retires the credits");
    const auto &vertices = batch->vertices;
    const auto bounds = std::minmax_element(
        vertices.begin(), vertices.end(), [](const auto &a, const auto &b) { return a.px < b.px; });
    expect(bounds.first->px == static_cast<float>(replacement_cell.x) - 0.5f &&
               bounds.second->px == static_cast<float>(replacement_cell.x) + 0.5f,
           "the CPU successor draws the relocated stone at its exact authored x bounds");
    size_t terminal_count = 0, successor_count = 0;
    uint64_t successor_job{};
    for (size_t index = 0; index < 64; ++index)
    {
      JobStageSpan span;
      if (!UJobStageTrace::Get(index, span))
        break;
      if (span.cx != coord.x || span.cy != coord.y || span.cz != coord.z)
        continue;
      terminal_count += span.job_id == failed_job && span.stage == JobStage::Cancelled &&
                        span.terminal_reason == JobTerminalReason::GpuPipelineFailed;
      if (span.job_id > failed_job && span.stage == JobStage::Published &&
          span.outcome == static_cast<uint8_t>(InstallResult::Published))
      {
        ++successor_count;
        successor_job = span.job_id;
      }
    }
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    expect(terminal_count == 1 && successor_count == 1 && successor_job != failed_job &&
               cache.GetPublishCount(coord) == publish + 1 && glGetError() == GL_NO_ERROR,
           "one cancelled GPU job and one distinct CPU job account for the publication");
    std::cout << "mutable_read_cache case=" << int(mode) << " failed_job=" << failed_job
              << " cpu_job=" << successor_job << " staging_generation=" << failed_staging_generation
              << " publish_delta=1 old_draw_preserved=1 exact_candidate_retired=1\n";
  }
}
} // namespace gpu_packed_mutable_read_fixture
} // namespace cutum
