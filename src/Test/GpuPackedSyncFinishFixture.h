#pragma once

#include "Test/GpuPackedKickStorageFixture.h"
#include <cstddef>

namespace cutum::gpu_packed_sync_finish_fixture
{
using gpu_packed_kick_fixture::Access;
using gpu_packed_kick_fixture::Check;
using gpu_packed_kick_fixture::Status;
using gpu_packed_kick_fixture::Ticket;

constexpr int kPatchSide = 8;
constexpr size_t kTopQuads = kPatchSide * kPatchSide;
constexpr BlockId kTopFirst = 33000;

inline ChunkMeshSnapshot MakeTopPatch()
{
  const auto solid = gpu_packed_kick_fixture::kPreviousShell;
  auto snapshot = gpu_packed_kick_fixture::MakeSolidSnapshot(solid, 0, 12);
  snapshot.shellBlocks.fill(solid);
  snapshot.shellNeighborState.fill(static_cast<uint8_t>(NeighborLoadState::Loaded));
  for (int x = 3; x < 3 + kPatchSide; ++x)
    for (int z = 3; z < 3 + kPatchSide; ++z)
    {
      const auto index = x + CHUNK_SIZE * (CHUNK_SIZE - 1) + CHUNK_SIZE * CHUNK_SIZE * z;
      const auto top_neighbor = 3 * ChunkMeshSnapshot::kShellFaceCells + z + x * CHUNK_SIZE;
      snapshot.blocks[index] = static_cast<BlockId>(kTopFirst + (x - 3) * kPatchSide + z - 3);
      snapshot.shellBlocks[top_neighbor] = BLOCK_AIR;
      snapshot.shellNeighborState[top_neighbor] = static_cast<uint8_t>(NeighborLoadState::Air);
    }
  return snapshot;
}

// The normal driver performs both actual submissions. Faults are introduced
// only at the second fence wait or between the quad copy and that same fence.
class FinishProbe
{
public:
  enum class Mode { ObserveRanges, Timeout, InvalidPalette };

  explicit FinishProbe(Mode mode, size_t range_prefix = SIZE_MAX, GLuint zero_word = 0)
      : ProbeMode(mode), RangePrefix(range_prefix), ZeroWord(zero_word)
  {
    Active = this;
    __glewFenceSync = Fence;
    __glewClientWaitSync = Wait;
    __glewDeleteSync = Delete;
    __glewCopyBufferSubData = Copy;
  }
  ~FinishProbe()
  {
    __glewFenceSync = OriginalFence;
    __glewClientWaitSync = OriginalWait;
    __glewDeleteSync = OriginalDelete;
    __glewCopyBufferSubData = OriginalCopy;
    Active = nullptr;
  }

  GLsync quad_fence{};
  size_t fences{}, counter_deletions{}, quad_deletions{}, quad_waits{}, altered_copies{};
  size_t range_start_attempts{SIZE_MAX}, range_start_live{}, timeouts{};
  bool quad_fence_was_live{};

private:
  const Mode ProbeMode;
  const size_t RangePrefix;
  const GLuint ZeroWord;
  PFNGLFENCESYNCPROC OriginalFence = __glewFenceSync;
  PFNGLCLIENTWAITSYNCPROC OriginalWait = __glewClientWaitSync;
  PFNGLDELETESYNCPROC OriginalDelete = __glewDeleteSync;
  PFNGLCOPYBUFFERSUBDATAPROC OriginalCopy = __glewCopyBufferSubData;
  static inline FinishProbe *Active{};

  static GLsync GLAPIENTRY Fence(GLenum condition, GLbitfield flags)
  {
    auto &probe = *Active;
    const GLsync fence = probe.OriginalFence(condition, flags);
    if (++probe.fences == 2)
      probe.quad_fence = fence;
    return fence;
  }
  static GLenum GLAPIENTRY Wait(GLsync fence, GLbitfield flags, GLuint64 timeout)
  {
    auto &probe = *Active;
    const bool quad = fence && fence == probe.quad_fence;
    if (quad)
    {
      ++probe.quad_waits;
      probe.quad_fence_was_live = glIsSync(fence) == GL_TRUE;
      if (probe.ProbeMode == Mode::Timeout && probe.quad_waits == 1)
      {
        ++probe.timeouts;
        return GL_TIMEOUT_EXPIRED;
      }
    }
    const GLenum result = probe.OriginalWait(fence, flags, timeout);
    if (quad && probe.ProbeMode == Mode::ObserveRanges &&
        (result == GL_ALREADY_SIGNALED || result == GL_CONDITION_SATISFIED))
    {
      std::lock_guard lock(observation::StateMutex);
      probe.range_start_attempts = observation::State.attempts;
      probe.range_start_live = observation::State.live;
      observation::State.peak = observation::State.live;
      if (probe.RangePrefix != SIZE_MAX)
        observation::State.fail_after = observation::State.attempts + probe.RangePrefix;
    }
    return result;
  }
  static void GLAPIENTRY Delete(GLsync fence)
  {
    auto &probe = *Active;
    if (fence && fence == probe.quad_fence)
      ++probe.quad_deletions;
    else
      ++probe.counter_deletions;
    probe.OriginalDelete(fence);
  }
  static void GLAPIENTRY Copy(GLenum read, GLenum write, GLintptr from, GLintptr to, GLsizeiptr size)
  {
    auto &probe = *Active;
    probe.OriginalCopy(read, write, from, to, size);
    if (probe.ProbeMode == Mode::InvalidPalette && probe.fences == 1 && to == 16 &&
        size == kTopQuads * sizeof(PackedQuad))
    {
      // A server copy works for persistent immutable storage as well as the
      // mutable PBO. The GPU mesh stays intact. Index zero is reserved for AIR.
      GLint previous{};
      glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
      glBindBuffer(GL_COPY_READ_BUFFER, probe.ZeroWord);
      probe.OriginalCopy(GL_COPY_READ_BUFFER, write, 0, to + offsetof(PackedQuad, word1), sizeof(uint32_t));
      glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previous));
      ++probe.altered_copies;
    }
  }
};

inline void CheckRanges(Check expect, const std::vector<GpuBlockDrawRange> &ranges)
{
  expect(ranges.size() == kTopQuads && ranges.capacity() == 72,
         "64 unique top rectangles produce fresh capacity history 32, 48, 72");
  for (size_t i = 0; i < ranges.size(); ++i)
  {
    const auto &range = ranges[i];
    expect(range.blockId == kTopFirst + i && range.quadOffset == i && range.quadCount == 1 &&
               !range.Transparent && !range.AlphaCutout,
           "the top-plane workgroup preserves all authored material IDs and offsets");
  }
}

inline void CheckFenceRetirement(Check expect, const FinishProbe &probe)
{
  expect(probe.fences == 2 && probe.counter_deletions == 1 && probe.quad_deletions == 1 &&
             probe.quad_fence && probe.quad_fence_was_live && glIsSync(probe.quad_fence) == GL_FALSE,
         "both actual fences are retired and the exact quad fence has been deleted once");
}

inline void CheckEmptyResult(Check expect, const GpuMeshProcessResult &result)
{
  expect(!result.success && result.slotIndex == -1 && !result.slotKey.IsValid() &&
             result.quadCount == 0 && result.blockRanges.capacity() == 0 &&
             !result.hasFullyDarkFace && !result.hasLitDrawableFace,
         "failed synchronous delivery clears all provisional output and releases its range allocation");
}

inline void Run(Check expect, UBlockRegistry &registry)
{
  expect(StlSourceStorage::SupportedProfile(), "the fixture uses the pinned MSVC Release allocation profile");
  const auto prior_snapshot =
      gpu_packed_kick_fixture::MakeSolidSnapshot(gpu_packed_kick_fixture::kPreviousShell, 0, 15);
  const auto snapshot = MakeTopPatch();
  gpu_packed_kick_fixture::SnapshotBytes original{};
  std::memcpy(original.data(), &snapshot, original.size());
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  UGpuMeshPipeline pipeline;
  expect(pipeline.Init(UGpuMeshPipeline::kReadbackRing + 2),
         "the real pipeline provides a committed draw, candidate and eight simultaneous leases");
  auto &allocator = pipeline.GetAllocator();
  GpuMeshProcessResult prior;
  expect(pipeline.ProcessSnapshot(prior_snapshot, registry, prior) &&
             prior.quadCount == gpu_packed_kick_fixture::kFaceCount,
         "the previous drawable is real output of the synchronous API");
  allocator.BindCommittedSlot(prior_snapshot.coord, prior.slotIndex);
  const auto *old_draw = allocator.GetSlot(prior_snapshot.coord);
  expect(old_draw && old_draw->still_live_draw, "the actual predecessor staging slot is committed");
  const auto old_generation = old_draw->generation;
  const auto old_faces = gpu_packed_kick_fixture::ReadFaces(allocator, prior.slotIndex);
  const auto free_staging = allocator.GetFreeSlotCount();
  const auto check_unchanged = [&] {
    const auto ring = Access::Ring(pipeline);
    expect(std::none_of(ring.first.begin(), ring.first.end(), [](bool leased) { return leased; }) &&
               allocator.GetFreeSlotCount() == free_staging && allocator.GetSlot(snapshot.coord) == old_draw &&
               old_draw->still_live_draw && old_draw->generation == old_generation &&
               old_draw->QuadCount == gpu_packed_kick_fixture::kFaceCount &&
               std::memcmp(original.data(), &snapshot, original.size()) == 0,
           "failure retires the candidate staging/readback leases and preserves the original capture and drawable");
    const auto actual = gpu_packed_kick_fixture::ReadFaces(allocator, prior.slotIndex);
    expect(std::memcmp(old_faces.data(), actual.data(), sizeof(actual)) == 0 && glGetError() == GL_NO_ERROR,
           "the committed predecessor retains exact GPU bytes and GL keeps a clean error state");
  };

  size_t range_prefixes{}, range_peak{};
  {
    FinishProbe probe(FinishProbe::Mode::ObserveRanges);
    GpuMeshProcessResult result;
    observation::Scope observe;
    expect(pipeline.ProcessSnapshot(snapshot, registry, result) && result.quadCount == kTopQuads &&
               !result.hasFullyDarkFace && result.hasLitDrawableFace,
           "calibrate the exact synchronous finish using the authored top-plane mesh");
    const auto measured = observation::Snapshot();
    expect(probe.range_start_attempts != SIZE_MAX && probe.range_start_live == 2048,
           "allocation calibration starts after the second real wait with only the ticket palette live");
    range_prefixes = measured.attempts - probe.range_start_attempts;
    range_peak = measured.peak - probe.range_start_live;
    expect(range_prefixes == 3 && range_peak == (48 + 72) * sizeof(GpuBlockDrawRange),
           "three actual fresh range allocations include overlapping old and new storage");
    CheckRanges(expect, result.blockRanges);
    CheckFenceRetirement(expect, probe);
    expect(allocator.ReleaseStagingSlot(result.slotKey), "baseline result transfers its staging lease");
    result = {};
    expect(observation::Snapshot().live == 0 && observation::Snapshot().blocks == 0,
           "baseline caller release retires all measured allocation backing");
  }
  check_unchanged();

  for (size_t prefix = 0; prefix < range_prefixes; ++prefix)
  {
    {
      FinishProbe probe(FinishProbe::Mode::ObserveRanges, prefix);
      GpuMeshProcessResult result;
      observation::Scope observe;
      expect(!pipeline.ProcessSnapshot(snapshot, registry, result),
             "each actual ordinary range allocation refusal returns false from synchronous ProcessSnapshot");
      const auto actual = observation::Snapshot();
      expect(probe.range_start_attempts != SIZE_MAX && actual.attempts == probe.range_start_attempts + prefix + 1 &&
                 actual.refusals == 1 && actual.live == 0 && actual.blocks == 0,
             "the exact failing range attempt leaves zero owned temporary heap");
      CheckEmptyResult(expect, result);
      CheckFenceRetirement(expect, probe);
    }
    check_unchanged();
  }

  {
    FinishProbe probe(FinishProbe::Mode::Timeout);
    GpuMeshProcessResult result;
    expect(!pipeline.ProcessSnapshot(snapshot, registry, result) && probe.timeouts == 1 && probe.quad_waits == 1,
           "the actual second fence timeout abandons the synchronous ticket");
    CheckEmptyResult(expect, result);
    CheckFenceRetirement(expect, probe);
  }
  check_unchanged();

  GLuint zero_word{};
  constexpr uint32_t zero = 0;
  glGenBuffers(1, &zero_word);
  glBindBuffer(GL_COPY_READ_BUFFER, zero_word);
  glBufferData(GL_COPY_READ_BUFFER, sizeof(zero), &zero, GL_STATIC_DRAW);
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  {
    FinishProbe probe(FinishProbe::Mode::InvalidPalette, SIZE_MAX, zero_word);
    GpuMeshProcessResult result;
    expect(!pipeline.ProcessSnapshot(snapshot, registry, result) && probe.altered_copies == 1,
           "a bad palette index in the actual quad PBO fails after its fence is consumed");
    CheckEmptyResult(expect, result);
    CheckFenceRetirement(expect, probe);
  }
  glDeleteBuffers(1, &zero_word);
  check_unchanged();

  {
    FinishProbe probe(FinishProbe::Mode::Timeout);
    Ticket ticket;
    const auto staging = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    expect(pipeline.KickComputePasses(snapshot, registry, snapshot.coord, staging.Index(), ticket, catalog.get()),
           "the asynchronous control submits the same real mesh");
    glFinish();
    expect(pipeline.TryCompleteCountersAndEmit(ticket, registry, 0) == Status::Ready,
           "the asynchronous ticket reaches the real quad fence");
    const auto fence = ticket.fence;
    const auto ring = Access::Ring(pipeline);
    uint32_t count{};
    bool dark{}, lit{};
    std::vector<GpuBlockDrawRange> ranges;
    expect(pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark, &lit, 0) == Status::NotReady &&
               probe.timeouts == 1 && ticket.fence == fence && !probe.quad_deletions &&
               pipeline.OwnsReadbackSlot(ticket) && Access::Ring(pipeline) == ring &&
               allocator.OwnsStagingSlot(staging) && ranges.empty(),
           "asynchronous NotReady retains its original fence, ring generation and staging owner");
    glFinish();
    expect(pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark, &lit, 0) == Status::Ready &&
               count == kTopQuads && lit && !dark && !pipeline.OwnsReadbackSlot(ticket) &&
               probe.quad_waits == 2 && allocator.ReleaseStagingSlot(staging),
           "the same asynchronous ticket completes on its second poll");
    CheckRanges(expect, ranges);
    CheckFenceRetirement(expect, probe);
  }
  check_unchanged();

  const auto staging = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  gpu_packed_kick_fixture::CheckFullRing(expect, pipeline, snapshot, registry, catalog.get(), staging);
  expect(allocator.ReleaseStagingSlot(staging), "all staging and readback owners can be acquired again");
  check_unchanged();
  GpuMeshProcessResult recovered;
  expect(pipeline.ProcessSnapshot(snapshot, registry, recovered) && recovered.quadCount == kTopQuads &&
             allocator.OwnsStagingSlot(recovered.slotKey) && allocator.GetSlot(snapshot.coord) == old_draw,
         "ordinary synchronous retry produces an eligible replacement while the old draw remains committed");
  CheckRanges(expect, recovered.blockRanges);
  allocator.BindCommittedSlot(snapshot.coord, recovered.slotIndex);
  expect(pipeline.HasGpuMesh(snapshot.coord) && allocator.GetSlot(snapshot.coord) != old_draw &&
             !old_draw->allocated && allocator.GetFreeSlotCount() == free_staging && glGetError() == GL_NO_ERROR,
         "explicit publication retires the old draw and installs the recovered staging slot once");
  std::cout << "gpu_packed_sync_finish range_prefixes=" << range_prefixes << " range_peak=" << range_peak
            << " top_quads=" << kTopQuads
            << " sync_timeout=1 malformed_palette=1 same_async_ticket=1 fences_retired=1"
            << " readback_reused=8 old_draw_preserved=1 recovered=1\n";
}
} // namespace cutum::gpu_packed_sync_finish_fixture
