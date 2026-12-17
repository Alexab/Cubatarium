#pragma once

#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Gl/ComputeBufferBindings.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Test/GpuPackedSyncFinishFixture.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/FlatLightingPipeline.h"
#include <optional>

namespace cutum::gpu_packed_async_range_fixture
{
using gpu_packed_kick_fixture::Check;
using gpu_packed_sync_finish_fixture::FinishProbe;
using gpu_packed_sync_finish_fixture::kPatchSide;
using gpu_packed_sync_finish_fixture::kTopFirst;
using gpu_packed_sync_finish_fixture::kTopQuads;
inline constexpr BlockId kSolid = gpu_packed_kick_fixture::kPreviousShell;
inline constexpr size_t kHistogramBins = 64;
inline constexpr size_t kFacesPerBlock = 6;
inline constexpr size_t kHistogramQuads = kHistogramBins * kFacesPerBlock;
using HistogramFaces = std::array<PackedQuad, kHistogramQuads>;
using HistogramPalette = std::array<BlockId, kHistogramBins + 1>;

inline glm::ivec3 HistogramCell(size_t ordinal)
{
  return {2 + 3 * static_cast<int>(ordinal % 4),
          2 + 3 * static_cast<int>(ordinal / 4 % 4),
          2 + 3 * static_cast<int>(ordinal / 16)};
}

inline HistogramFaces ReadHistogramFaces(const UGpuMeshSlotAllocator &allocator, int index)
{
  HistogramFaces faces{};
  GLint previous{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
  glBindBuffer(GL_COPY_READ_BUFFER, allocator.GetQuadSsbo());
  glGetBufferSubData(GL_COPY_READ_BUFFER,
                     allocator.GetSlotByIndex(index)->OffsetQuads * sizeof(PackedQuad),
                     sizeof(faces), faces.data());
  glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previous));
  return faces;
}

class HistogramCallerBindings
{
public:
  explicit HistogramCallerBindings(Check expect)
  {
    const char *source = "#version 430\nlayout(local_size_x=1) in;\nvoid main() {}\n";
    const auto shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    Program = glCreateProgram();
    glAttachShader(Program, shader);
    glLinkProgram(Program);
    glDeleteShader(shader);
    GLint linked{}, alignment{};
    glGetProgramiv(Program, GL_LINK_STATUS, &linked);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &alignment);
    expect(Program && linked == GL_TRUE && alignment > 0,
           "caller has an actual distinct linked GL program and SSBO alignment");
    Stride = ((GLintptr{64} + alignment - 1) / alignment) * alignment;
    glGenBuffers(static_cast<GLsizei>(Buffers.size()), Buffers.data());
    for (const auto buffer : Buffers)
    {
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
      glBufferData(GL_SHADER_STORAGE_BUFFER, 4 * Stride, nullptr, GL_DYNAMIC_DRAW);
    }
    expect(Buffers[0] && Buffers[1] && glGetError() == GL_NO_ERROR,
           "caller owns distinct indexed and generic buffer objects");
  }

  ~HistogramCallerBindings()
  {
    glUseProgram(0);
    glDeleteProgram(Program);
    glDeleteBuffers(static_cast<GLsizei>(Buffers.size()), Buffers.data());
  }

  void Bind() const
  {
    glUseProgram(Program);
    for (GLuint index = 0; index < 3; ++index)
      glBindBufferRange(GL_SHADER_STORAGE_BUFFER, index, Buffers[0],
                        (index + 1) * Stride, (index + 1) * 16);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, Buffers[1]);
  }

  bool Matches() const
  {
    GLint program{}, buffer{};
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &buffer);
    if (program != static_cast<GLint>(Program) || buffer != static_cast<GLint>(Buffers[1]))
      return false;
    for (GLuint index = 0; index < 3; ++index)
    {
      GLint name{};
      GLint64 start{}, size{};
      glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, index, &name);
      glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, index, &start);
      glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, index, &size);
      if (name != static_cast<GLint>(Buffers[0]) ||
          start != (index + 1) * Stride || size != (index + 1) * 16)
        return false;
    }
    return true;
  }

private:
  const ComputeBufferBindings<3> Restore;
  GLuint Program{};
  std::array<GLuint, 2> Buffers{};
  GLintptr Stride{};
};

class HistogramProbe
{
public:
  explicit HistogramProbe(size_t prefix = SIZE_MAX) : Prefix(prefix)
  {
    Active = this;
    __glewGetBufferSubData = Read;
    __glewBufferSubData = Update;
    __glewDispatchCompute = Dispatch;
    __glewCopyBufferSubData = Copy;
  }

  ~HistogramProbe()
  {
    __glewGetBufferSubData = OriginalRead;
    __glewBufferSubData = OriginalUpdate;
    __glewDispatchCompute = OriginalDispatch;
    __glewCopyBufferSubData = OriginalCopy;
    Active = nullptr;
  }

  bool ExactHistogram() const
  {
    return reads == 1 && counts[0] == 0 && counts[kGpuBlockTypePaletteCapacity] == 0 &&
           counts.back() == 1 &&
           std::all_of(counts.begin() + 1, counts.begin() + 1 + kHistogramBins,
                       [](uint32_t count) { return count == kFacesPerBlock; }) &&
           std::none_of(counts.begin() + 1 + kHistogramBins,
                        counts.begin() + kGpuBlockTypePaletteCapacity,
                        [](uint32_t count) { return count != 0; });
  }

  size_t reads{}, count_resets{}, offset_uploads{}, dispatches{}, copies{};
  GLint histogram_program{}, scatter_program{};
  bool exact_dispatches{true};
  GLintptr copy_offset{-1};
  GLsizeiptr copy_bytes{};
  observation::Counts before_ranges{};

private:
  static constexpr size_t kCountsWords = kGpuBlockTypePaletteCapacity + 2;
  std::array<uint32_t, kCountsWords> counts{};
  const size_t Prefix;
  PFNGLGETBUFFERSUBDATAPROC OriginalRead = __glewGetBufferSubData;
  PFNGLBUFFERSUBDATAPROC OriginalUpdate = __glewBufferSubData;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLCOPYBUFFERSUBDATAPROC OriginalCopy = __glewCopyBufferSubData;
  static inline HistogramProbe *Active{};

  static void GLAPIENTRY Read(GLenum target, GLintptr offset, GLsizeiptr size, void *data)
  {
    auto &probe = *Active;
    probe.OriginalRead(target, offset, size, data);
    if (target == GL_SHADER_STORAGE_BUFFER && offset == 0 &&
        size == static_cast<GLsizeiptr>(sizeof(probe.counts)))
    {
      ++probe.reads;
      std::memcpy(probe.counts.data(), data, sizeof(probe.counts));
      std::lock_guard lock(observation::StateMutex);
      probe.before_ranges = observation::State;
      if (probe.Prefix != SIZE_MAX)
      {
        observation::State.peak = observation::State.live;
        observation::State.fail_after = observation::State.attempts + probe.Prefix;
      }
    }
  }

  static void GLAPIENTRY Update(GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
  {
    auto &probe = *Active;
    if (target == GL_SHADER_STORAGE_BUFFER && offset == 0)
    {
      probe.count_resets += size == static_cast<GLsizeiptr>(sizeof(probe.counts));
      probe.offset_uploads += size == static_cast<GLsizeiptr>(kGpuBlockTypePaletteCapacity * sizeof(uint32_t));
    }
    probe.OriginalUpdate(target, offset, size, data);
  }

  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    auto &probe = *Active;
    if (++probe.dispatches == 1)
      glGetIntegerv(GL_CURRENT_PROGRAM, &probe.histogram_program);
    if (probe.dispatches == 2)
      glGetIntegerv(GL_CURRENT_PROGRAM, &probe.scatter_program);
    probe.exact_dispatches &= x == kHistogramQuads / 64 && y == 1 && z == 1;
    probe.OriginalDispatch(x, y, z);
  }

  static void GLAPIENTRY Copy(GLenum read, GLenum write, GLintptr from, GLintptr to, GLsizeiptr size)
  {
    auto &probe = *Active;
    ++probe.copies;
    if (read == GL_COPY_READ_BUFFER && write == GL_COPY_WRITE_BUFFER && from == 0)
    {
      probe.copy_offset = to;
      probe.copy_bytes = size;
    }
    probe.OriginalCopy(read, write, from, to, size);
  }
};

inline void CheckHistogramRanges(Check expect, const std::vector<GpuBlockDrawRange> &ranges,
                                const HistogramPalette &palette, const HistogramFaces &faces)
{
  expect(ranges.size() == kHistogramBins && ranges.capacity() == 72,
         "64 histogram bins produce the fresh range capacity history 32, 48, 72");
  std::array<bool, kHistogramBins> seen{};
  for (size_t i = 0; i < ranges.size(); ++i)
  {
    const auto &range = ranges[i];
    const auto ordinal = static_cast<size_t>(range.blockId - kTopFirst);
    expect(ordinal < seen.size() && !seen[ordinal] && range.blockId == palette[i + 1] &&
               range.quadOffset == i * kFacesPerBlock && range.quadCount == kFacesPerBlock &&
               !range.Transparent && !range.AlphaCutout,
           "each sorted range resolves a distinct authored full block ID with six quads");
    seen[ordinal] = true;
    const auto cell = HistogramCell(ordinal);
    unsigned face_mask = 0;
    for (size_t j = 0; j < range.quadCount; ++j)
    {
      const auto &quad = faces[range.quadOffset + j];
      expect(static_cast<size_t>(quad.Face()) < kFacesPerBlock && quad.X() == cell.x && quad.Y() == cell.y &&
                 quad.Z() == cell.z && quad.W() == 1 && quad.H() == 1 &&
                 static_cast<size_t>(quad.BlockType()) == i + 1 &&
                 quad.SkyLight() == 15 && quad.BlockLight() == 0,
             "the sorted GPU payload preserves the authored cell, full-ID mapping and flat light");
      face_mask |= 1u << quad.Face();
    }
    expect(face_mask == 0x3f, "each bin preserves both orientations of all three axes");
  }
}

inline void BuildTopWindow(UBlockWorld &world, glm::ivec3 coord)
{
  auto &manager = world.GetChunkManager();
  auto &center = *manager.GetChunk(coord);
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        center.SetBlockLocal({x, y, z}, kSolid);

  for (int axis = 0; axis < 3; ++axis)
    for (int step : {-1, 1})
    {
      glm::ivec3 neighbor_coord = coord;
      neighbor_coord[axis] += step;
      manager.EnsureChunk(neighbor_coord);
      auto &neighbor = *manager.GetChunk(neighbor_coord);
      const auto u = (axis + 1) % 3;
      const auto v = (axis + 2) % 3;
      glm::ivec3 local{};
      local[axis] = step > 0 ? 0 : CHUNK_SIZE - 1;
      for (local[v] = 0; local[v] < CHUNK_SIZE; ++local[v])
        for (local[u] = 0; local[u] < CHUNK_SIZE; ++local[u])
        {
          const bool window = axis == 1 && step == 1 &&
              local.x >= 3 && local.x < 3 + kPatchSide &&
              local.z >= 3 && local.z < 3 + kPatchSide;
          neighbor.SetBlockLocal(local, window ? BLOCK_AIR : kSolid);
        }
    }
  for (int x = 3; x < 3 + kPatchSide; ++x)
    for (int z = 3; z < 3 + kPatchSide; ++z)
      center.SetBlockLocal({x, CHUNK_SIZE - 1, z},
                           static_cast<BlockId>(kTopFirst + (x - 3) * kPatchSide + z - 3));
}

// A fresh asynchronous counter fence would leave the new kick Dispatched
// until the next drain. Select the existing inline counter fallback to
// exercise Queued -> Kicked -> Pass C in one actual cache call.
template <class Capture>
class SameDrainFinishDriver
{
public:
  SameDrainFinishDriver(bool enabled, Capture &capture) : Enabled(enabled), CaptureKicked(capture)
  {
    if (Enabled)
    {
      Active = this;
      __glewFenceSync = Fence;
      __glewClientWaitSync = Wait;
    }
  }
  ~SameDrainFinishDriver()
  {
    if (Enabled)
    {
      __glewFenceSync = OriginalFence;
      __glewClientWaitSync = OriginalWait;
      Active = nullptr;
    }
  }

  bool ActualFenceWaits() const
  {
    const auto signaled = [](GLenum status) {
      return status == GL_ALREADY_SIGNALED || status == GL_CONDITION_SATISFIED;
    };
    return fence_requests == 3 && counter_fence && quad_fence &&
           counter_waits == 1 && quad_waits == 1 &&
           counter_timeout == 8'000'000 && quad_timeout == 0 &&
           signaled(counter_result) && signaled(quad_result);
  }

private:
  const bool Enabled;
  Capture &CaptureKicked;
  PFNGLFENCESYNCPROC OriginalFence = __glewFenceSync;
  PFNGLCLIENTWAITSYNCPROC OriginalWait = __glewClientWaitSync;
  static inline SameDrainFinishDriver *Active{};
  GLsync counter_fence{}, quad_fence{};
  GLuint64 counter_timeout{}, quad_timeout{};
  GLenum counter_result{}, quad_result{};
  unsigned fence_requests{}, counter_waits{}, quad_waits{};

  static GLsync GLAPIENTRY Fence(GLenum condition, GLbitfield flags)
  {
    auto &driver = *Active;
    ++driver.fence_requests;
    if (driver.fence_requests == 1)
      return nullptr;
    const auto fence = driver.OriginalFence(condition, flags);
    if (driver.fence_requests == 2)
      driver.counter_fence = fence;
    if (driver.fence_requests == 3)
      driver.quad_fence = fence;
    return fence;
  }

  static GLenum GLAPIENTRY Wait(GLsync fence, GLbitfield flags, GLuint64 timeout)
  {
    auto &driver = *Active;
    if (driver.fence_requests == 2 && fence == driver.counter_fence && fence)
    {
      ++driver.counter_waits;
      driver.counter_timeout = timeout;
      glFinish();
      return driver.counter_result = driver.OriginalWait(fence, flags, timeout);
    }
    if (driver.fence_requests == 3 && fence == driver.quad_fence && fence)
    {
      ++driver.quad_waits;
      driver.quad_timeout = timeout;
      glFinish();
      driver.CaptureKicked();
      return driver.quad_result = driver.OriginalWait(fence, flags, timeout);
    }
    return driver.OriginalWait(fence, flags, timeout);
  }
};

struct PhaseControl
{
  void *context{};
  void (*begin)(void *, Check, UGpuMeshPipeline &, const ChunkMeshSnapshot &,
                UBlockRegistry &, const BlockDefinitionCatalog *, uint64_t,
                bool, size_t){};
  void (*seed)(void *, const UGpuMeshPipeline::GpuApplyTicket &){};
  void (*refused)(void *, const ChunkMeshSnapshot &, UBlockRegistry &,
                 const BlockDefinitionCatalog *){};
  void (*end)(void *){};
  bool measure_success{};
};

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings, bool histogram = false, const PhaseControl *phase = nullptr)
{
  const auto storage = histogram ? UGpuMeshPipeline::HistogramRangeStorageUpper
                                 : UGpuMeshPipeline::OrdinaryRangeStorageUpper;
  const size_t storage_domain = histogram ? kGpuBlockTypePaletteCapacity - 1
                                          : UGpuMeshSlotAllocator::kMaxQuadsPerSlot;
  const auto fixture_storage = storage(kTopQuads);
  const auto max_storage = storage(storage_domain);
  const auto empty_storage = storage(0);
  const auto outside_storage = storage(storage_domain + 1);
  expect(fixture_storage.reallocation_peak.supported && fixture_storage.reallocation_peak.requested == 1920 &&
             fixture_storage.retained_capacity.requested == 1152 &&
             max_storage.reallocation_peak.supported &&
             max_storage.reallocation_peak.requested == (histogram ? 32830 : 73758) &&
             max_storage.retained_capacity.requested == (histogram ? 19687 : 44247) &&
             empty_storage.reallocation_peak.supported && empty_storage.reallocation_peak.requested == 0 &&
             !outside_storage.reallocation_peak.supported,
         "the fixture cardinality and full source-derived range domain have separate bounds");

  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  auto &credits = UPipelineAdmission::Get();
  constexpr size_t range_prefixes = 3;
  const size_t cases = histogram ? range_prefixes : 2 * range_prefixes;
  for (size_t test = 0; test < cases; ++test)
  {
    const bool same_drain = test >= range_prefixes;
    const size_t prefix = test % range_prefixes;
    const auto gpu_baseline = credits.GpuPendingBytes();
    const auto result_baseline = credits.ResultPendingBytes();
    const glm::ivec3 coord(0, 0, 0);
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetBlock({8, 8, 8}, kSolid);
    UGpuGreedyMesher backend;
    UChunkMeshCache cache;
    cache.SetMesherBackend(&backend);
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(coord, 4, 1);
    CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + (phase ? 3 : 2));
    auto &pipeline = *cache.GetGpuMeshPipeline();
    auto &allocator = pipeline.GetAllocator();
    UFlatLightingPipeline flat;
    const auto admit = [&] {
      cache.MarkDirtyPriority(coord);
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(coord);
      auto snapshot = CacheAccess::CaptureOwned(cache, world, coord);
      const auto revision = snapshot.sourceRevision;
      const auto epoch = snapshot.sourceWorldEpoch;
      auto &demand = cache.GetRenderDemandStore();
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(),
                        0, 1.0, epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                        chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      expect(CacheAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(snapshot), registry) &&
                 cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "the actual worker accepts and completes the captured Flat geometry");
      const auto ready = cache.InspectPublicationStorage({});
      expect(ready.completed_results == 1 && ready.completed_gpu_snapshots == 1,
             "the worker result owns a real deferred GPU snapshot");
      cache.DrainAsyncMeshResults(world, registry, 1);
      expect(cache.GetPendingGpuAppliesCount() == 1 && credits.GpuPendingBytes() > gpu_baseline &&
                 credits.ResultPendingBytes() > result_baseline,
             "ordinary cache admission binds both real credits to the pending GPU payload");
    };

    admit();
    for (int step = 0; step < 8 && cache.GetPendingGpuAppliesCount(); ++step)
    {
      CacheAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    const auto *prior = allocator.GetSlot(coord);
    expect(cache.GetPendingGpuAppliesCount() == 0 && cache.HasLiveGpuDraw(coord) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && prior &&
               prior->QuadCount == gpu_packed_kick_fixture::kFaceCount &&
               credits.GpuPendingBytes() == gpu_baseline && credits.ResultPendingBytes() == result_baseline,
           "actual worker, cache and driver first establish a current packed predecessor");
    const auto prior_index = static_cast<int>(prior->OffsetQuads / UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
    const auto prior_generation = prior->generation;
    const auto prior_faces = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
    const auto previous = cache.GetPublishCount(coord);
    auto *old_ranges = CacheAccess::PublishedPackedRanges(cache, coord).data();

    if (histogram)
      for (size_t i = 0; i < kHistogramBins; ++i)
        world.SetBlock(HistogramCell(i), static_cast<BlockId>(kTopFirst + i));
    else
      BuildTopWindow(world, coord);
    admit();
    const auto &queued = CacheAccess::PackedRangePending(cache);
    const auto queued_snapshot = queued.snapshot;
    const auto *catalog = queued.inputCatalog.get();
    const auto *result_credit = queued.resultCredit.get();
    const auto *gpu_credit = queued.gpuCredit.get();
    const auto result_charged = credits.ResultPendingBytes();
    const auto gpu_charged = credits.GpuPendingBytes();
    const auto revision = queued.sourceRevision;
    const auto job = queued.stageTrace.job_id;
    const auto initial_kicks = cache.GetLastGpuKickN();
    expect(queued.phase == decltype(queued.phase)::Queued && !queued.ticket.valid &&
               !queued.ticket.fence && !queued.ticket.slotKey.IsValid() &&
               job && catalog == registry.GetDefinitionsCatalogSnapshot().get() &&
               result_credit && result_credit->Held() && gpu_credit && gpu_credit->Held() &&
               !cache.IsChunkMeshDirty(coord),
           "the actual queued worker packet owns the immutable request and both admission guards");
    if (phase)
      phase->begin(phase->context, expect, pipeline, queued_snapshot, registry, catalog,
                   job, same_drain, prefix);

    FinishProbe probe(FinishProbe::Mode::ObserveRanges, histogram ? SIZE_MAX : prefix);
    if (same_drain)
    {
      cache.SetColumnLoadedNoMeshPressure(1);
    }
    else
    {
      CacheAccess::KickOnly(cache, registry);
      expect(CacheAccess::AdvancePackedToKicked(cache, registry), "the real candidate obtains its packed quad fence");
      glFinish();
      if (phase)
        phase->seed(phase->context, CacheAccess::PackedRangePending(cache).ticket);
    }

    auto *owner = &queued;
    bool captured = false;
    GpuStagingSlotKey staging;
    decltype(gpu_packed_kick_fixture::Access::Ring(pipeline)) ring{};
    int readback_index = -1;
    uint64_t readback_generation{};
    size_t free_slots{};
    observation::Counts at_start;
    gpu_packed_kick_fixture::SnapshotBytes bytes{};
    std::optional<HistogramCallerBindings> caller;
    HistogramFaces original_quads{};
    HistogramPalette palette{};
    const BlockId *palette_data{};
    auto capture_kicked = [&] {
      expect(!captured && cache.GetPendingGpuAppliesCount() == 1,
             "the real quad wait observes one Kicked worker owner");
      captured = true;
      owner = &CacheAccess::PackedRangePending(cache);
      staging = owner->ticket.slotKey;
      ring = gpu_packed_kick_fixture::Access::Ring(pipeline);
      readback_index = owner->ticket.pboIndex;
      readback_generation = owner->ticket.readbackKey.Generation();
      free_slots = allocator.GetFreeSlotCount();
      at_start = observation::Snapshot();
      const auto &kicked = owner->snapshot;
      std::memcpy(bytes.data(), &kicked, bytes.size());
      expect(owner->phase == decltype(owner->phase)::Kicked && owner->ticket.valid &&
                 !owner->ticket.awaitingCounters &&
                 owner->ticket.quadCount == (histogram ? kHistogramQuads : kTopQuads) &&
                 owner->ticket.fence && pipeline.OwnsReadbackSlot(owner->ticket) &&
                 allocator.OwnsStagingSlot(staging) && owner->stageTrace.job_id == job &&
                 owner->sourceRevision == revision && owner->inputCatalog.get() == catalog &&
                 owner->resultCredit.get() == result_credit && owner->gpuCredit.get() == gpu_credit &&
                 kicked.sourceWorldEpoch == queued_snapshot.sourceWorldEpoch &&
                 kicked.sourceCaptureGeneration == queued_snapshot.sourceCaptureGeneration &&
                 kicked.blocks == queued_snapshot.blocks && kicked.fluid_packed == queued_snapshot.fluid_packed &&
                 kicked.light_packed == queued_snapshot.light_packed && kicked.shellBlocks == queued_snapshot.shellBlocks &&
                 kicked.outerShellBlocks == queued_snapshot.outerShellBlocks && kicked.shellFluid == queued_snapshot.shellFluid &&
                 kicked.shellNeighborState == queued_snapshot.shellNeighborState &&
                 kicked.paddedLight == queued_snapshot.paddedLight && kicked.lightHaloSignatures == queued_snapshot.lightHaloSignatures,
             "the original queued request reaches the correct Kicked phase with both driver keys");
    };
    {
      SameDrainFinishDriver driver(same_drain, capture_kicked);
      std::optional<HistogramProbe> histogram_probe;
      if (histogram)
      {
        const auto &ticket = CacheAccess::PackedRangePending(cache).ticket;
        expect(ticket.blockPalette.size() == palette.size() && ticket.blockPalette[0] == BLOCK_AIR,
               "the real emitted candidate owns all 64 full-ID palette entries");
        std::copy_n(ticket.blockPalette.data(), palette.size(), palette.begin());
        palette_data = ticket.blockPalette.data();
        original_quads = ReadHistogramFaces(allocator, ticket.slotIndex);
        caller.emplace(expect);
        caller->Bind();
        expect(caller->Matches() && glGetError() == GL_NO_ERROR,
               "the caller binds a distinct program and three nonzero indexed ranges");
        histogram_probe.emplace(prefix);
      }
      observation::Scope observe;
      if (!same_drain)
        capture_kicked();
      CacheAccess::DrainPacked(cache, world, registry);
      const auto spent = observation::Snapshot();
      const auto range_start_attempts = histogram ? histogram_probe->before_ranges.attempts
                                                 : probe.range_start_attempts;
      const auto range_start_live = histogram ? histogram_probe->before_ranges.live
                                             : probe.range_start_live;
      expect(captured && range_start_attempts != SIZE_MAX && range_start_live == at_start.live &&
                 spent.attempts == range_start_attempts + prefix + 1 &&
                 spent.refusals == 1 && spent.live == at_start.live && spent.blocks == at_start.blocks,
             "one real range refusal frees all partially assembled output and stops the drain quantum");
      if (histogram)
      {
        constexpr std::array<size_t, range_prefixes> request_words = {32, 48, 72};
        constexpr std::array<size_t, range_prefixes> peak_words = {0, 32, 32 + 48};
        expect(histogram_probe->ExactHistogram() && histogram_probe->count_resets == 1 &&
                   histogram_probe->exact_dispatches && histogram_probe->dispatches == 1 &&
                   histogram_probe->histogram_program != 0 && histogram_probe->offset_uploads == 0 &&
                   histogram_probe->copies == 0 && spent.max_request == request_words[prefix] * sizeof(GpuBlockDrawRange) &&
                   spent.peak == range_start_live + peak_words[prefix] * sizeof(GpuBlockDrawRange) &&
                   caller->Matches() && glGetError() == GL_NO_ERROR,
               "the exact histogram read reaches the selected allocation and restores the caller before any scatter or copy");
      }
      if (same_drain)
        expect(driver.ActualFenceWaits() && cache.GetLastGpuKickN() == initial_kicks + 1,
               "one normal Kick under pressure and both real waits reach Pass C in the same quantum");
    }
    if (same_drain)
      cache.SetColumnLoadedNoMeshPressure(0);
    expect(cache.GetPendingGpuAppliesCount() == 1 && !CacheAccess::HasHeldPackedDelivery(cache) &&
               &CacheAccess::PackedRangePending(cache) == owner && owner->stageTrace.job_id == job &&
               owner->sourceRevision == revision && CacheAccess::TracksSource(cache, coord, revision) &&
               owner->inputCatalog.get() == catalog && owner->resultCredit.get() == result_credit &&
               result_credit->Held() && owner->gpuCredit.get() == gpu_credit && gpu_credit->Held() &&
               credits.ResultPendingBytes() == result_charged && credits.GpuPendingBytes() == gpu_charged &&
               allocator.GetFreeSlotCount() == free_slots && allocator.OwnsStagingSlot(owner->ticket.slotKey) &&
               owner->ticket.slotKey.Index() == staging.Index() &&
               owner->ticket.slotKey.Generation() == staging.Generation() &&
               owner->ticket.pboIndex == readback_index &&
               owner->ticket.readbackKey.Generation() == readback_generation &&
               pipeline.OwnsReadbackSlot(owner->ticket) && gpu_packed_kick_fixture::Access::Ring(pipeline) == ring &&
               owner->ticket.fence == (histogram ? probe.quad_fence : nullptr) && owner->ticket.valid &&
               std::memcmp(bytes.data(), &owner->snapshot, bytes.size()) == 0,
           "the same pending owner retains both leases, credits, immutable inputs and expected fence state");
    if (histogram)
    {
      const auto after = ReadHistogramFaces(allocator, staging.Index());
      expect(probe.fences == 2 && probe.counter_deletions == 1 && probe.quad_deletions == 0 &&
                 probe.quad_waits == 0 && probe.quad_fence && glIsSync(probe.quad_fence) == GL_TRUE &&
                 owner->ticket.blockPalette.data() == palette_data && owner->ticket.blockPalette.size() == palette.size() &&
                 std::equal(palette.begin(), palette.end(), owner->ticket.blockPalette.begin()) &&
                 std::memcmp(original_quads.data(), after.data(), sizeof(after)) == 0,
             "histogram refusal retains the original live quad fence, palette and every staged GPU byte");
    }
    else
      gpu_packed_sync_finish_fixture::CheckFenceRetirement(expect, probe);
    const auto after_refusal = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
    expect(cache.GetPublishCount(coord) == previous && !cache.IsChunkMeshDirty(coord) &&
               cache.GetChunkMeshRevision(coord) == revision && cache.HasLiveGpuDraw(coord) &&
               allocator.GetSlot(coord) == prior && prior->still_live_draw && prior->generation == prior_generation &&
               CacheAccess::PublishedPackedRanges(cache, coord).data() == old_ranges &&
               std::memcmp(prior_faces.data(), after_refusal.data(), sizeof(after_refusal)) == 0 &&
               glGetError() == GL_NO_ERROR,
           "allocation refusal preserves the predecessor geometry, revision and publication without requeue");

    if (phase)
      phase->refused(phase->context, queued_snapshot, registry, catalog);

    std::optional<observation::Scope> success_observation;
    if (phase && phase->measure_success && !observation::Snapshot().live)
      success_observation.emplace();
    if (histogram)
    {
      HistogramProbe retry;
      const auto offset = static_cast<GLintptr>(owner->ticket.slotOffsetQuads * sizeof(PackedQuad));
      CacheAccess::DrainPacked(cache, world, registry);
      expect(retry.ExactHistogram() && retry.exact_dispatches && retry.count_resets == 1 &&
                 retry.dispatches == 2 && retry.histogram_program != 0 && retry.scatter_program != 0 &&
                 retry.histogram_program != retry.scatter_program && retry.offset_uploads == 1 &&
                 retry.copies == 1 && retry.copy_offset == offset &&
                 retry.copy_bytes == static_cast<GLsizeiptr>(sizeof(HistogramFaces)) &&
                 probe.quad_deletions == 1 &&
                 glIsSync(probe.quad_fence) == GL_FALSE,
             "retry completes one histogram, one scatter and one exact sorted copy, then deletes the original fence");
    }
    else
      CacheAccess::DrainPacked(cache, world, registry);
    const auto *successor = allocator.GetSlot(coord);
    expect(cache.GetPublishCount(coord) == previous + 1 && cache.GetPendingGpuAppliesCount() == 0 &&
               !CacheAccess::HasHeldPackedDelivery(cache) && !CacheAccess::TracksSource(cache, coord, revision) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && cache.HasLiveGpuDraw(coord) &&
               successor == allocator.GetSlotByIndex(staging.Index()) && successor->still_live_draw &&
               successor->generation == staging.Generation() && !prior->allocated &&
               credits.ResultPendingBytes() == result_baseline && credits.GpuPendingBytes() == gpu_baseline &&
               probe.fences == 2 && probe.quad_waits == (histogram ? 0u : 1u) && glGetError() == GL_NO_ERROR,
           "the next drain publishes the same staging generation once without another kick or recapture");
    const auto &ranges = CacheAccess::PublishedPackedRanges(cache, coord);
    if (histogram)
    {
      const auto sorted = ReadHistogramFaces(allocator, staging.Index());
      CheckHistogramRanges(expect, ranges, palette, sorted);
      const auto by_words = [](const PackedQuad &a, const PackedQuad &b) {
        return a.word0 != b.word0 ? a.word0 < b.word0 : a.word1 < b.word1;
      };
      auto canonical = sorted;
      std::sort(canonical.begin(), canonical.end(), by_words);
      std::sort(original_quads.begin(), original_quads.end(), by_words);
      expect(std::memcmp(canonical.data(), original_quads.data(), sizeof(canonical)) == 0 &&
                 glGetError() == GL_NO_ERROR,
             "the accepted scatter preserves the complete face set including both packed words");
    }
    else
      gpu_packed_sync_finish_fixture::CheckRanges(expect, ranges);
    success_observation.reset();
    if (phase)
      phase->end(phase->context);
    if (!phase && test + 1 == cases)
    {
      const auto fresh = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      const auto current = CacheAccess::CaptureOwned(cache, world, coord);
      const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
      gpu_packed_kick_fixture::CheckFullRing(expect, pipeline, current, registry, current_catalog.get(), fresh);
      expect(allocator.ReleaseStagingSlot(fresh), "all eight readback and staging leases can be reused");
    }
  }
  if (histogram)
    std::cout << "gpu_packed_histogram_ranges prefixes=3 pass_b_prefixes=3 faces=384 bins=64 histogram_read_bytes=4104"
              << " caller_binding_restores=3 retained_fences=3 refusal_scatters=0 refusal_copies=0"
              << " same_owner_scatters=3 same_owner_copies=3 same_owner_publications=3 readback_reused=8"
              << " refused_requests=512,768,1152 refusal_peaks=0,512,1280 retained=1152 fixture_upper=1920"
              << " full_upper=32830 full_retained=19687\n";
  else
    std::cout << "gpu_packed_async_ranges prefixes=6 pass_b_prefixes=3 pass_c_prefixes=3"
              << " pass_c_real_counter_waits=3 pass_c_real_quad_waits=3 faces=64 retained=1152 fixture_upper=1920"
              << " full_upper=73758 full_retained=44247"
              << " real_credit_pairs=6 old_draws_preserved=6 same_owner_publications=6 readback_reused=8\n";
}
} // namespace cutum::gpu_packed_async_range_fixture
