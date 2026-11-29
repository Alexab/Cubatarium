#pragma once

#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GpuPackedKickStorage.h"
#include <array>
#include <cstring>
#include <iostream>

// OrdinaryNewObservation.h is included by the Decor driver.
namespace cutum
{
struct GpuPackedKickStorageTestAccess
{
  static auto Ring(const UGpuMeshPipeline &pipeline)
  {
    std::array<bool, UGpuMeshPipeline::kReadbackRing> in_use{};
    std::copy_n(pipeline.ReadbackInUse, in_use.size(), in_use.begin());
    return std::make_pair(in_use, pipeline.ReadbackGenerations_);
  }

  static auto Scratch(const UGpuMeshPipeline &pipeline)
  {
    return std::array<const void *, 5>{
        pipeline.ScratchQuads.data(), pipeline.ScratchQuadsSorted.data(),
        pipeline.ScratchOccWords.data(), pipeline.ScratchBlockWords.data(),
        pipeline.ScratchLightWords.data()};
  }

  static size_t ScratchBytes(const UGpuMeshPipeline &pipeline)
  {
    StlSourceStorage used;
    used.VectorBacking(pipeline.ScratchQuads);
    used.VectorBacking(pipeline.ScratchQuadsSorted);
    used.VectorBacking(pipeline.ScratchOccWords);
    used.VectorBacking(pipeline.ScratchBlockWords);
    used.VectorBacking(pipeline.ScratchLightWords);
    return used.bytes.requested;
  }
};

namespace gpu_packed_kick_fixture
{
using Check = void (*)(bool, const char *);
using Ticket = UGpuMeshPipeline::GpuApplyTicket;
using Status = UGpuMeshPipeline::GpuFinishStatus;
using Access = GpuPackedKickStorageTestAccess;

constexpr size_t kInteriorTypes = kGpuBlockTypePaletteCapacity - 2;
constexpr BlockId kInteriorFirst = 33000;
constexpr BlockId kPreviousShell = 65000;
constexpr BlockId kReplacementShell = 65001;
constexpr size_t kFaceCount = 6;
using SlotFaces = std::array<PackedQuad, kFaceCount>;
using SnapshotBytes = std::array<unsigned char, sizeof(ChunkMeshSnapshot)>;

inline ChunkMeshSnapshot MakeSolidSnapshot(BlockId shell, size_t interior_types, int sky)
{
  ChunkMeshSnapshot snapshot;
  snapshot.coord = {0, -3, 0};
  snapshot.blocks.fill(shell);
  snapshot.shellNeighborState.fill(static_cast<uint8_t>(NeighborLoadState::Air));
  snapshot.light_packed.fill(PackLight(sky, 3));
  snapshot.paddedLight.fill(PackLight(sky, 3));
  size_t next = 0;
  for (int z = 1; z < CHUNK_SIZE - 1 && next < interior_types; ++z)
    for (int y = 1; y < CHUNK_SIZE - 1 && next < interior_types; ++y)
      for (int x = 1; x < CHUNK_SIZE - 1 && next < interior_types; ++x)
        snapshot.blocks[x + CHUNK_SIZE * y + CHUNK_SIZE * CHUNK_SIZE * z] =
            static_cast<BlockId>(kInteriorFirst + next++);
  return snapshot;
}

class KickDriverCalls
{
public:
  KickDriverCalls()
  {
    Active = this;
    __glewBufferData = Upload;
    __glewBufferSubData = Update;
    __glewDispatchCompute = Dispatch;
    __glewCopyBufferSubData = Copy;
    __glewFenceSync = Fence;
  }
  ~KickDriverCalls()
  {
    __glewBufferData = OriginalUpload;
    __glewBufferSubData = OriginalUpdate;
    __glewDispatchCompute = OriginalDispatch;
    __glewCopyBufferSubData = OriginalCopy;
    __glewFenceSync = OriginalFence;
    Active = nullptr;
  }

  bool NoSubmission() const
  {
    return uploads == 0 && updates == 0 && dispatches == 0 && copies == 0 && fences == 0;
  }

  size_t uploads{}, updates{}, dispatches{}, copies{}, fences{}, first_upload_live{};
  std::array<GLsizeiptr, 5> upload_bytes{};

private:
  PFNGLBUFFERDATAPROC OriginalUpload = __glewBufferData;
  PFNGLBUFFERSUBDATAPROC OriginalUpdate = __glewBufferSubData;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLCOPYBUFFERSUBDATAPROC OriginalCopy = __glewCopyBufferSubData;
  PFNGLFENCESYNCPROC OriginalFence = __glewFenceSync;
  static inline KickDriverCalls *Active{};

  static void GLAPIENTRY Upload(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
  {
    auto &calls = *Active;
    if (calls.uploads == 0)
      calls.first_upload_live = observation::Snapshot().live;
    if (calls.uploads < calls.upload_bytes.size())
      calls.upload_bytes[calls.uploads] = size;
    ++calls.uploads;
    calls.OriginalUpload(target, size, data, usage);
  }
  static void GLAPIENTRY Update(GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
  {
    ++Active->updates;
    Active->OriginalUpdate(target, offset, size, data);
  }
  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    ++Active->dispatches;
    Active->OriginalDispatch(x, y, z);
  }
  static void GLAPIENTRY Copy(GLenum read, GLenum write, GLintptr from, GLintptr to, GLsizeiptr size)
  {
    ++Active->copies;
    Active->OriginalCopy(read, write, from, to, size);
  }
  static GLsync GLAPIENTRY Fence(GLenum condition, GLbitfield flags)
  {
    ++Active->fences;
    return Active->OriginalFence(condition, flags);
  }
};

inline SlotFaces ReadFaces(const UGpuMeshSlotAllocator &allocator, int index)
{
  SlotFaces faces{};
  const auto quad_offset = allocator.GetSlotByIndex(index)->OffsetQuads;
  glBindBuffer(GL_COPY_READ_BUFFER, allocator.GetQuadSsbo());
  glGetBufferSubData(GL_COPY_READ_BUFFER, quad_offset * sizeof(PackedQuad),
                     sizeof(faces), faces.data());
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  return faces;
}

inline void CheckRefusal(Check expect, const UGpuMeshPipeline &pipeline,
                         const GpuStagingSlotKey &staging, const Ticket &ticket)
{
  expect(!ticket.valid && !ticket.awaitingCounters && !ticket.fence && ticket.pboIndex == -1 &&
             ticket.blockPalette.capacity() == 0 &&
             ticket.slotKey.Index() == staging.Index() &&
             ticket.slotKey.Generation() == staging.Generation() &&
             pipeline.GetAllocator().OwnsStagingSlot(staging) &&
             pipeline.GetAllocator().OwnsStagingSlot(ticket.slotKey) &&
             pipeline.GetAllocator().GetSlotByIndex(staging.Index())->QuadCount == 0 &&
             !pipeline.OwnsReadbackSlot(ticket),
         "failed Kick leaves the original staging slot with its caller and acquires no readback lease");
}

inline void CheckAllocationRefusals(Check expect, UGpuMeshPipeline &pipeline,
                                    const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
                                    const BlockDefinitionCatalog *catalog,
                                    const GpuStagingSlotKey &staging, size_t prefixes,
                                    size_t retained_scratch)
{
  const auto &allocator = pipeline.GetAllocator();
  expect(allocator.OwnsStagingSlot(staging), "the refusal fixture owns a real staging slot");
  const auto ring_before = Access::Ring(pipeline);
  const auto scratch_before = Access::Scratch(pipeline);
  SlotFaces staging_bytes;
  staging_bytes.fill({0xA55105FFu, 0x5AA010FFu});
  glBindBuffer(GL_COPY_WRITE_BUFFER, allocator.GetQuadSsbo());
  glBufferSubData(GL_COPY_WRITE_BUFFER,
                  allocator.GetSlotByIndex(staging.Index())->OffsetQuads * sizeof(PackedQuad),
                  sizeof(staging_bytes), staging_bytes.data());
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  SnapshotBytes original{};
  std::memcpy(original.data(), &snapshot, original.size());
  for (size_t prefix = 0; prefix < prefixes; ++prefix)
  {
    Ticket refused;
    KickDriverCalls calls;
    observation::Scope observe(prefix);
    const bool kicked = pipeline.KickComputePasses(snapshot, registry, snapshot.coord,
                                                   staging.Index(), refused, catalog);
    const auto observed = observation::Snapshot();
    expect(!kicked && calls.NoSubmission() && observed.attempts == prefix + 1 &&
               observed.refusals == 1 && observed.live == 0 && observed.blocks == 0 &&
               Access::Ring(pipeline) == ring_before && Access::Scratch(pipeline) == scratch_before &&
               Access::ScratchBytes(pipeline) == retained_scratch &&
               std::memcmp(original.data(), &snapshot, original.size()) == 0,
           "actual allocation refusal retires the temporary allocations before any ring or GL change");
    CheckRefusal(expect, pipeline, staging, refused);
  }
  const auto after = ReadFaces(pipeline.GetAllocator(), staging.Index());
  expect(std::memcmp(staging_bytes.data(), after.data(), sizeof(after)) == 0 &&
             glGetError() == GL_NO_ERROR,
         "all refused prefixes preserve the actual unpublished slot bytes");
}

inline observation::Counts CompleteKick(Check expect, UGpuMeshPipeline &pipeline,
                                         const ChunkMeshSnapshot &snapshot, BlockId shell,
                                         UBlockRegistry &registry, const BlockDefinitionCatalog *catalog,
                                         const GpuStagingSlotKey &staging, const GpuPackedKickHeap &heap)
{
  expect(pipeline.GetAllocator().OwnsStagingSlot(staging), "the positive fixture owns a real staging slot");
  Ticket ticket;
  observation::Counts measured;
  const auto before = Access::Scratch(pipeline);
  {
    KickDriverCalls calls;
    observation::Scope observe;
    expect(pipeline.KickComputePasses(snapshot, registry, snapshot.coord,
                                       staging.Index(), ticket, catalog),
           "packed Kick succeeds for the saturated independent palette");
    measured = observation::Snapshot();
    const std::array<GLsizeiptr, 5> expected_upload_bytes{
        kGpuFaceVisibilityVolume * sizeof(uint32_t), CHUNK_VOLUME * sizeof(uint32_t),
        packed_kick_detail::kBlockWordCount * sizeof(uint32_t),
        packed_kick_detail::kLightWordCount * sizeof(uint32_t), 4 * sizeof(uint32_t)};
    const bool calls_match = calls.uploads == 5 && calls.updates == 0 &&
                             calls.upload_bytes == expected_upload_bytes &&
                             calls.dispatches == 2 && calls.copies == 1 && calls.fences == 1;
    const bool heap_matches = measured.peak == heap.additional_peak && measured.live == heap.ticket_palette &&
                              measured.blocks == 1 && measured.refusals == 0 &&
                              calls.first_upload_live == measured.live;
    if (!calls_match || !heap_matches)
      std::cerr << "gpu_packed_kick actual_peak=" << measured.peak << " expected_peak=" << heap.additional_peak
                << " allocations=" << measured.attempts << " live=" << measured.live
                << " first_upload_live=" << calls.first_upload_live << " uploads=" << calls.uploads
                << " updates=" << calls.updates << " dispatches=" << calls.dispatches
                << " copies=" << calls.copies << " fences=" << calls.fences << '\n';
    expect(calls_match && heap_matches,
           "measured Kick agrees with the finite host envelope and uploads with only its palette live");
  }
  expect(Access::Scratch(pipeline) == before && Access::ScratchBytes(pipeline) == heap.scratch_retained &&
             pipeline.OwnsReadbackSlot(ticket) && pipeline.GetAllocator().OwnsStagingSlot(staging) &&
             ticket.awaitingCounters && ticket.fence &&
             ticket.blockPalette.size() == kGpuBlockTypePaletteCapacity &&
             ticket.blockPalette.capacity() == kGpuBlockTypePaletteCapacity &&
             ticket.blockPalette[0] == BLOCK_AIR && ticket.blockPalette[1] == shell,
         "first phase holds the genuine readback lease and exact compact palette");
  for (size_t i = 0; i < kInteriorTypes; ++i)
    expect(ticket.blockPalette[i + 2] == kInteriorFirst + i,
           "palette preserves its exact first-occurrence order and full 16-bit types");

  glFinish();
  const auto emit = pipeline.TryCompleteCountersAndEmit(ticket, registry, 0);
  const bool emit_matches = emit == Status::Ready && ticket.quadCount == kFaceCount &&
                            pipeline.OwnsReadbackSlot(ticket) && !ticket.awaitingCounters && ticket.fence;
  if (!emit_matches)
    std::cerr << "gpu_packed_kick emit=" << static_cast<int>(emit) << " quads=" << ticket.quadCount << '\n';
  expect(emit_matches,
         "the actual counter phase hands off the lease to the packed quad phase");
  glFinish();
  uint32_t count = 0;
  bool dark = true, lit = false;
  std::vector<GpuBlockDrawRange> ranges;
  expect(pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark, &lit, 0) == Status::Ready &&
             count == kFaceCount && ranges.size() == 1 && ranges[0].blockId == shell &&
             ranges[0].quadOffset == 0 && ranges[0].quadCount == kFaceCount &&
             !ranges[0].Transparent && !ranges[0].AlphaCutout && !dark && lit &&
             !ticket.fence && !pipeline.OwnsReadbackSlot(ticket),
         "six packed boundary faces resolve to one exact 16-bit material and release the lease");
  const auto faces = ReadFaces(pipeline.GetAllocator(), staging.Index());
  unsigned face_mask = 0;
  for (const auto &face : faces)
  {
    const int side = face.Face();
    expect(side >= 0 && side < 6 && face.W() == CHUNK_SIZE && face.H() == CHUNK_SIZE &&
               face.X() == (side == 1 ? CHUNK_SIZE - 1 : 0) &&
               face.Y() == (side == 4 ? CHUNK_SIZE - 1 : 0) &&
               face.Z() == (side == 0 ? CHUNK_SIZE - 1 : 0) &&
               face.BlockType() == 1 && face.SkyLight() == (shell == kPreviousShell ? 15 : 12) &&
               face.BlockLight() == 3,
           "real packed words match the six authored shell planes and their light");
    face_mask |= 1u << side;
  }
  ticket = {};
  expect(face_mask == 0x3f && observation::Snapshot().live == 0 &&
             observation::Snapshot().blocks == 0 && glGetError() == GL_NO_ERROR,
         "all six face directions and temporary palette retirement are observed");
  return measured;
}

inline void CheckFullRing(Check expect, UGpuMeshPipeline &pipeline,
                          const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
                          const BlockDefinitionCatalog *catalog, const GpuStagingSlotKey &staging)
{
  auto &allocator = pipeline.GetAllocator();
  std::array<Ticket, UGpuMeshPipeline::kReadbackRing> active;
  for (auto &ticket : active)
  {
    const int slot = allocator.AllocateStagingSlot(false);
    expect(slot >= 0 && pipeline.KickComputePasses(snapshot, registry, snapshot.coord, slot, ticket, catalog) &&
               pipeline.OwnsReadbackSlot(ticket) && ticket.awaitingCounters && ticket.fence,
           "all eight readback leases originate from actual submitted Kick calls");
  }
  const auto ring_full = Access::Ring(pipeline);
  expect(!pipeline.HasFreeReadbackSlot(), "the eight actual submissions fill the ring");
  {
    Ticket refused;
    KickDriverCalls calls;
    observation::Scope observe(0);
    expect(!pipeline.KickComputePasses(snapshot, registry, snapshot.coord, staging.Index(), refused, catalog) &&
               calls.NoSubmission() && observation::Snapshot().attempts == 0 &&
               Access::Ring(pipeline) == ring_full,
           "a ninth Kick returns without new allocations, GL work or ring changes");
    CheckRefusal(expect, pipeline, staging, refused);
  }
  glFinish();
  for (auto &ticket : active)
  {
    expect(pipeline.OwnsReadbackSlot(ticket), "each real lease survives the refused ninth submission");
    glDeleteSync(ticket.fence);
    ticket.fence = nullptr;
    pipeline.ReleaseReadbackSlot(ticket);
    expect(allocator.ReleaseStagingSlot(ticket.slotKey), "cancellation retires its own staging slot");
  }
  expect(pipeline.HasFreeReadbackSlot(), "cancellation makes the real ring available again");
}

inline void Run(Check expect, UBlockRegistry &registry)
{
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto heap = GpuPackedKickRequestedHeap(kInteriorTypes + 1);
  expect(catalog && heap.supported && !GpuPackedKickRequestedHeap(kGpuBlockTypePaletteCapacity).supported &&
             heap.scratch_retained == 72483 && heap.palette_stage_peak == 51278 &&
             heap.additional_peak == 272462 && heap.scratch_and_kick_peak == 344945,
         "the pinned MSVC profile covers the full representable packed palette");
  const auto original = MakeSolidSnapshot(kPreviousShell, kInteriorTypes, 15);
  const auto replacement = MakeSolidSnapshot(kReplacementShell, kInteriorTypes, 12);
  const auto overfull = MakeSolidSnapshot(kReplacementShell, kInteriorTypes + 1, 12);
  size_t cold_prefixes{}, warm_prefixes{};
  {
    UGpuMeshPipeline pipeline;
    // Prior draw plus candidate plus all eight simultaneous readback leases.
    constexpr uint32_t slots = UGpuMeshPipeline::kReadbackRing + 2;
    expect(pipeline.Init(slots) && Access::ScratchBytes(pipeline) == heap.scratch_retained,
           "Init allocates exactly the five retained scratch buffers");
    auto &allocator = pipeline.GetAllocator();
    const auto previous = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    cold_prefixes = CompleteKick(expect, pipeline, original, kPreviousShell,
                                 registry, catalog.get(), previous, heap).attempts;
    allocator.BindCommittedSlot(original.coord, previous.Index());
    const auto prior = ReadFaces(allocator, previous.Index());
    const auto *previous_slot = allocator.GetSlot(original.coord);
    expect(pipeline.HasGpuMesh(original.coord) && previous_slot && previous_slot->still_live_draw,
           "the prior drawable is the actual packed output already bound to this coordinate");

    const auto staging = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    CheckFullRing(expect, pipeline, replacement, registry, catalog.get(), staging);
    CheckAllocationRefusals(expect, pipeline, replacement, registry, catalog.get(),
                            staging, cold_prefixes, heap.scratch_retained);
    {
      const auto ring_before = Access::Ring(pipeline);
      Ticket refused;
      KickDriverCalls calls;
      observation::Scope observe;
      expect(!pipeline.KickComputePasses(overfull, registry, overfull.coord,
                                         staging.Index(), refused, catalog.get()) &&
                 calls.NoSubmission() && Access::Ring(pipeline) == ring_before &&
                 observation::Snapshot().peak <= heap.palette_stage_peak &&
                 observation::Snapshot().live == 0 && observation::Snapshot().blocks == 0,
             "one additional interior material rejects before submission and retires its full palette work");
      CheckRefusal(expect, pipeline, staging, refused);
    }
    warm_prefixes = CompleteKick(expect, pipeline, replacement, kReplacementShell,
                                 registry, catalog.get(), staging, heap).attempts;
    const auto after = ReadFaces(allocator, previous.Index());
    expect(warm_prefixes == cold_prefixes && allocator.GetSlot(original.coord) == previous_slot &&
               previous_slot->still_live_draw && previous_slot->QuadCount == kFaceCount &&
               std::memcmp(prior.data(), after.data(), sizeof(after)) == 0,
           "all warm prefixes and successful staging preserve the original published slot and its bytes");
    allocator.BindCommittedSlot(replacement.coord, staging.Index());
    expect(!previous_slot->allocated && pipeline.HasGpuMesh(replacement.coord),
           "only explicit publication promotes the retried staging slot and retires the previous draw");
  }
  {
    UGpuMeshPipeline pipeline;
    expect(pipeline.Init(1) && Access::ScratchBytes(pipeline) == heap.scratch_retained,
           "an independent fresh pipeline starts with the same exact scratch");
    auto &allocator = pipeline.GetAllocator();
    const auto staging = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    CheckAllocationRefusals(expect, pipeline, original, registry, catalog.get(),
                            staging, cold_prefixes, heap.scratch_retained);
    expect(CompleteKick(expect, pipeline, original, kPreviousShell,
                         registry, catalog.get(), staging, heap).attempts == cold_prefixes &&
               allocator.ReleaseStagingSlot(staging),
           "the same fresh staging owner succeeds after all cold refusal prefixes");
  }
  std::cout << "gpu_packed_kick_heap cold_prefixes=" << cold_prefixes << " warm_prefixes=" << warm_prefixes
            << " scratch_retained=" << heap.scratch_retained << " kick_peak=" << heap.additional_peak
            << " scratch_and_kick_peak=" << heap.scratch_and_kick_peak << " palette_live=" << heap.ticket_palette
            << " palette_stage_upper=" << heap.palette_stage_peak
            << " full_ring=8 ninth_attempts=0 palette_overflow=1 prior_preserved=1 recovered=2\n";
}
} // namespace gpu_packed_kick_fixture
} // namespace cutum
