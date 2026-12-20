#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
#include "Render/Gl/ComputeBufferBindings.h"
#endif
#include "Render/Mesh/PackedQuad.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Mesh/GpuPackedKickStorage.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Backend/DesktopCompute.h"
#include "Render/GlIncludes.h"
#include "glog/logging.h"
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <new>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace cutum
{
namespace
{

constexpr size_t kBlockTypeBuckets = 1024;
constexpr size_t kDarkFaceFlagIndex = kBlockTypeBuckets;
constexpr size_t kLitFaceFlagIndex = kBlockTypeBuckets + 1;
constexpr size_t kSortCountsWords = kBlockTypeBuckets + 2;
constexpr size_t kDrawRangeReserve = 32;
using packed_kick_detail::kBlockWordCount;
using packed_kick_detail::kLightWordCount;

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
bool ReadStorageBytesChecked(GLuint buffer, GLintptr offset, GLsizeiptr bytes,
                             void *destination)
{
  GLint previous = 0;
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previous);
  if (glGetError() != GL_NO_ERROR)
    return false;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, offset, bytes, destination);
  const bool valid = glGetError() == GL_NO_ERROR;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(previous));
  return valid;
}
#endif

/// BlockType is 10 bits → 1024 buckets. Stable counting sort (CPU fallback).
void CountingSortPackedQuadsByBlockType(std::vector<PackedQuad> &quads,
                                        std::vector<PackedQuad> &scratch,
                                        UBlockRegistry &registry,
                                        const std::vector<BlockId> &block_palette,
                                        std::vector<GpuBlockDrawRange> *out_ranges,
                                        bool *out_has_dark,
                                        bool *out_has_lit_drawable_face)
{
  std::array<uint32_t, kBlockTypeBuckets> counts{};
  bool has_dark = false;
  bool has_lit_drawable_face = false;
  for (const PackedQuad &q : quads)
  {
    ++counts[static_cast<size_t>(q.BlockType())];
    if (q.Face() != 5)
    {
      if (!has_dark && q.SkyLight() <= 0 && q.BlockLight() <= 0)
      {
        has_dark = true;
      }
      if (!has_lit_drawable_face &&
          (q.SkyLight() > 0 || q.BlockLight() > 0))
      {
        has_lit_drawable_face = true;
      }
    }
  }
  std::array<uint32_t, kBlockTypeBuckets> offsets{};
  uint32_t total = 0;
  for (size_t b = 0; b < kBlockTypeBuckets; ++b)
  {
    offsets[b] = total;
    total += counts[b];
  }
  if (out_ranges)
  {
    out_ranges->clear();
    out_ranges->reserve(32);
    for (size_t b = 0; b < kBlockTypeBuckets; ++b)
    {
      if (counts[b] == 0)
      {
        continue;
      }
      const BlockId bid =
          ResolveGpuBlockTypePaletteIndex(block_palette,
                                          static_cast<uint32_t>(b));
      if (bid == BLOCK_AIR)
      {
        continue;
      }
      GpuBlockDrawRange range;
      range.blockId = bid;
      range.quadOffset = offsets[b];
      range.quadCount = counts[b];
      range.Transparent = registry.IsTransparent(bid);
      range.AlphaCutout =
          registry.GetRenderStyle(bid) == BlockRenderStyle::Cutout;
      out_ranges->push_back(range);
    }
  }
  scratch.resize(quads.size());
  for (const PackedQuad &q : quads)
  {
    const size_t b = static_cast<size_t>(q.BlockType());
    scratch[offsets[b]++] = q;
  }
  quads.swap(scratch);
  if (out_has_dark)
  {
    *out_has_dark = has_dark;
  }
  if (out_has_lit_drawable_face)
  {
    *out_has_lit_drawable_face = has_lit_drawable_face;
  }
}

bool BuildRangesFromHistogram(const uint32_t *counts,
                              const uint32_t *exclusive_offsets,
                              UBlockRegistry &registry,
                              const std::vector<BlockId> &block_palette,
                              std::vector<GpuBlockDrawRange> *out_ranges)
{
  if (!out_ranges)
  {
    return true;
  }
  out_ranges->clear();
  out_ranges->reserve(kDrawRangeReserve);
  for (size_t b = 0; b < kBlockTypeBuckets; ++b)
  {
    if (counts[b] == 0)
    {
      continue;
    }
    BlockId bid = BLOCK_AIR;
    if (!TryResolveGpuBlockTypePaletteIndex(
            block_palette, static_cast<uint32_t>(b), bid))
    {
      out_ranges->clear();
      return false;
    }
    GpuBlockDrawRange range;
    range.blockId = bid;
    range.quadOffset = exclusive_offsets[b];
    range.quadCount = counts[b];
    range.Transparent = registry.IsTransparent(bid);
    range.AlphaCutout =
        registry.GetRenderStyle(bid) == BlockRenderStyle::Cutout;
    out_ranges->push_back(range);
  }
  return true;
}

/// Build draw ranges from emit order without reordering GPU quads — skips
/// full-slot glBufferSubData writeback after CPU readback (rim plan C1).
bool BuildRunLengthRangesFromUnsorted(const std::vector<PackedQuad> &quads,
                                      UBlockRegistry &registry,
                                      const std::vector<BlockId> &block_palette,
                                      std::vector<GpuBlockDrawRange> *out_ranges,
                                      bool *out_has_dark,
                                      bool *out_has_lit_drawable_face)
{
  bool has_dark = false;
  bool has_lit_drawable_face = false;
  if (out_ranges)
  {
    out_ranges->clear();
    out_ranges->reserve(kDrawRangeReserve);
  }
  uint32_t run_start = 0;
  BlockId run_id = BLOCK_AIR;
  bool have_run = false;
  for (uint32_t i = 0; i < static_cast<uint32_t>(quads.size()); ++i)
  {
    const PackedQuad &q = quads[i];
    BlockId bid = BLOCK_AIR;
    if (!TryResolveGpuBlockTypePaletteIndex(
            block_palette, static_cast<uint32_t>(q.BlockType()), bid))
    {
      if (out_ranges)
      {
        out_ranges->clear();
      }
      return false;
    }
    if (q.Face() != 5)
    {
      if (!has_dark && q.SkyLight() <= 0 && q.BlockLight() <= 0)
      {
        has_dark = true;
      }
      if (!has_lit_drawable_face &&
          (q.SkyLight() > 0 || q.BlockLight() > 0))
      {
        has_lit_drawable_face = true;
      }
    }
    if (!have_run)
    {
      run_start = i;
      run_id = bid;
      have_run = true;
      continue;
    }
    if (bid == run_id)
    {
      continue;
    }
    if (out_ranges)
    {
      GpuBlockDrawRange range;
      range.blockId = run_id;
      range.quadOffset = run_start;
      range.quadCount = i - run_start;
      range.Transparent = registry.IsTransparent(run_id);
      range.AlphaCutout =
          registry.GetRenderStyle(run_id) == BlockRenderStyle::Cutout;
      out_ranges->push_back(range);
    }
    run_start = i;
    run_id = bid;
  }
  if (have_run && out_ranges)
  {
    GpuBlockDrawRange range;
    range.blockId = run_id;
    range.quadOffset = run_start;
    range.quadCount =
        static_cast<uint32_t>(quads.size()) - run_start;
    range.Transparent = registry.IsTransparent(run_id);
    range.AlphaCutout =
        registry.GetRenderStyle(run_id) == BlockRenderStyle::Cutout;
    out_ranges->push_back(range);
  }
  if (out_has_dark)
  {
    *out_has_dark = has_dark;
  }
  if (out_has_lit_drawable_face)
  {
    *out_has_lit_drawable_face = has_lit_drawable_face;
  }
  return true;
}

bool ChunkHasTransparentOrCutout(const ChunkMeshSnapshot &snapshot,
                                 UBlockRegistry &registry)
{
  for (BlockId id : snapshot.blocks)
  {
    if (id != 0 && (registry.IsTransparent(id) ||
                    registry.GetRenderStyle(id) == BlockRenderStyle::Cutout))
    {
      return true;
    }
  }
  return false;
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)

GLuint CompileSortCompute(const char *src, const char *label)
{
  const GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok)
  {
    char log[512];
    glGetShaderInfoLog(sh, 512, nullptr, log);
    LOG(WARNING) << "[GpuMeshPipeline] " << label << " compile failed: " << log;
    glDeleteShader(sh);
    return 0;
  }
  const GLuint prog = glCreateProgram();
  glAttachShader(prog, sh);
  glLinkProgram(prog);
  glDeleteShader(sh);
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok)
  {
    LOG(WARNING) << "[GpuMeshPipeline] " << label << " link failed";
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

// Histogram + any-dark and any-lit surface flags.
// counts[0..1023]=BlockType hist, counts[1024]=dark, counts[1025]=lit.
const char *kSortHistCompute = R"(#version 430
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer Quads { uvec2 quads[]; };
layout(std430, binding = 1) buffer Counts { uint counts[]; };
uniform uint numQuads;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= numQuads) return;
  uvec2 q = quads[i];
  uint bt = q.y & 0x3FFu;
  atomicAdd(counts[bt], 1u);
  uint face = (q.x >> 25u) & 0x7u;
  uint sky = (q.y >> 10u) & 0xFu;
  uint blk = (q.y >> 14u) & 0xFu;
  if (face != 5u && sky == 0u && blk == 0u) {
    atomicOr(counts[1024u], 1u);
  }
  if (face != 5u && (sky > 0u || blk > 0u)) {
    atomicOr(counts[1025u], 1u);
  }
}
)";

// Scatter by BlockType using exclusive offsets (atomically advanced).
const char *kSortScatterCompute = R"(#version 430
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer Quads { uvec2 quads[]; };
layout(std430, binding = 1) buffer Offsets { uint offsets[]; };
layout(std430, binding = 2) writeonly buffer OutQuads { uvec2 outQuads[]; };
uniform uint numQuads;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= numQuads) return;
  uvec2 q = quads[i];
  uint bt = q.y & 0x3FFu;
  uint dst = atomicAdd(offsets[bt], 1u);
  outQuads[dst] = q;
}
)";

#endif

} // namespace

UGpuMeshPipeline::~UGpuMeshPipeline() { Shutdown(); }

UGpuMeshPipeline::OrdinaryRangeStorage
UGpuMeshPipeline::OrdinaryRangeStorageUpper(size_t quad_count) noexcept
{
  if (quad_count > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
    return {};
  StlSourceStorage peak, retained;
  if (quad_count)
  {
    // Emit order can return to a previously used material. One draw
    // range per quad is the full bound, independent of palette cardinality.
    size_t capacity = kDrawRangeReserve;
    size_t previous = 0;
    while (capacity < quad_count)
    {
      previous = capacity;
      capacity += capacity / 2;
    }
    retained.Buffer(capacity, sizeof(GpuBlockDrawRange));
    peak.Buffer(capacity, sizeof(GpuBlockDrawRange));
    peak.Buffer(previous, sizeof(GpuBlockDrawRange));
  }
  return {peak.bytes, retained.bytes};
}

UGpuMeshPipeline::OrdinaryRangeStorage
UGpuMeshPipeline::HistogramRangeStorageUpper(size_t nonair_bins) noexcept
{
  // Index zero is reserved for AIR. Each valid occupied histogram bin
  // contributes at most one range with the same growth as the ordinary path.
  if (nonair_bins >= kGpuBlockTypePaletteCapacity)
    return {};
  return OrdinaryRangeStorageUpper(nonair_bins);
}

packed_host_phase::Pipeline UGpuMeshPipeline::InspectPackedHostPipeline() const noexcept
{
  packed_host_phase::Pipeline result;
  result.identity = reinterpret_cast<uintptr_t>(this);
  result.staging_allocator = reinterpret_cast<uintptr_t>(&Allocator);
#if defined(_WIN32) && !defined(CUBATARIUM_GLES)
  result.context = reinterpret_cast<uintptr_t>(OwningContext);
#endif
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  result.storage = reinterpret_cast<uintptr_t>(ReadbackStorageIdentity_.get());
  for (size_t i = 0; i < result.leases.size(); ++i)
    if (ReadbackInUse[i])
      result.leases[i] = ReadbackGenerations_[i];
#endif
  StlSourceStorage storage;
  storage.VectorBacking(ScratchQuads);
  storage.VectorBacking(ScratchQuadsSorted);
  storage.VectorBacking(ScratchOccWords);
  storage.VectorBacking(ScratchBlockWords);
  storage.VectorBacking(ScratchLightWords);
  result.scratch = storage.bytes;
  return result;
}

packed_host_phase::Palette UGpuMeshPipeline::InspectPackedHostPalette(const GpuApplyTicket &ticket) noexcept
{
  StlSourceStorage storage;
  storage.VectorBacking(ticket.blockPalette);
  return {reinterpret_cast<uintptr_t>(ticket.blockPalette.data()), storage.bytes.requested,
          ticket.blockPalette.capacity(),
          ticket.readbackKey.Index(), ticket.readbackKey.Generation()};
}

bool UGpuMeshPipeline::Init(uint32_t max_slots)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)max_slots;
  return false;
#else
  // The cache can request packed extraction independently of the mesher.
  // Never publish packed-only sections if the draw program is unavailable.
  if (!CanUseDesktopPacked(GetActiveRenderBackendCaps()))
    return false;
#if defined(_WIN32)
  const auto current = wglGetCurrentContext();
  if (!current || (OwningContext && OwningContext != current))
    return false;
  OwningContext = current;
#endif
  if (!EnsureGpuOpaqueEmit(EmitState) || EmitState.PackedEmitProgram == 0)
  {
    LOG(WARNING) << "[GpuMeshPipeline] compute programs failed to compile";
    Shutdown();
    return false;
  }
  if (!Allocator.Init(max_slots))
  {
    LOG(WARNING) << "[GpuMeshPipeline] slot allocator init failed";
    Shutdown();
    return false;
  }

  SortHistProgram = CompileSortCompute(kSortHistCompute, "sort_hist");
  SortScatterProgram = CompileSortCompute(kSortScatterCompute, "sort_scatter");
  if (SortHistProgram && SortScatterProgram)
  {
    glGenBuffers(1, &SortCountsSsbo);
    glGenBuffers(1, &SortOffsetsSsbo);
    glGenBuffers(1, &SortScratchSsbo);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, SortCountsSsbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER,
                 static_cast<GLsizeiptr>(kSortCountsWords * sizeof(uint32_t)),
                 nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, SortOffsetsSsbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER,
                 static_cast<GLsizeiptr>(kBlockTypeBuckets * sizeof(uint32_t)),
                 nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, SortScratchSsbo);
    glBufferData(
        GL_SHADER_STORAGE_BUFFER,
        static_cast<GLsizeiptr>(UGpuMeshSlotAllocator::kMaxQuadsPerSlot *
                                sizeof(PackedQuad)),
        nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    LOG(INFO) << "[GpuMeshPipeline] GPU BlockType counting-sort ready";
  }
  else
  {
    LOG(WARNING) << "[GpuMeshPipeline] GPU sort unavailable — CPU fallback";
    ShutdownGpuSort();
  }

  Ready = true;
  ScratchQuads.reserve(UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
  ScratchQuadsSorted.reserve(UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
  ScratchOccWords.reserve(kGpuFaceVisibilityVolume);
  ScratchBlockWords.reserve(kBlockWordCount);
  ScratchLightWords.reserve(kLightWordCount);
  EnsureReadbackPbo();
  LOG(INFO) << "[GpuMeshPipeline] initialized with " << max_slots << " slots";
  return true;
#endif
}

void UGpuMeshPipeline::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::PackedPool, Allocator.GetQuadSsbo());
  out.Add(Role::PackedPool, Allocator.GetIndirectBuffer());
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  InspectGpuOpaqueEmitBuffers(EmitState, Role::PackedCompute, out);
  for (const auto name : {SortCountsSsbo, SortOffsetsSsbo, SortScratchSsbo})
    out.Add(Role::PackedCompute, name);
  for (const auto name : ReadbackPbos)
    out.Add(Role::PackedReadback, name);
  for (const auto name : RectsHoldSsbo)
    out.Add(Role::PackedReadback, name);
#endif
}

void UGpuMeshPipeline::ShutdownGpuSort()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (SortHistProgram)
  {
    glDeleteProgram(SortHistProgram);
    SortHistProgram = 0;
  }
  if (SortScatterProgram)
  {
    glDeleteProgram(SortScatterProgram);
    SortScatterProgram = 0;
  }
  if (SortCountsSsbo)
  {
    glDeleteBuffers(1, &SortCountsSsbo);
    SortCountsSsbo = 0;
  }
  if (SortOffsetsSsbo)
  {
    glDeleteBuffers(1, &SortOffsetsSsbo);
    SortOffsetsSsbo = 0;
  }
  if (SortScratchSsbo)
  {
    glDeleteBuffers(1, &SortScratchSsbo);
    SortScratchSsbo = 0;
  }
#endif
}

void UGpuMeshPipeline::Shutdown()
{
#if defined(_WIN32) && !defined(CUBATARIUM_GLES)
  if (OwningContext && OwningContext != wglGetCurrentContext())
    return;
  OwningContext = nullptr;
#endif
  Allocator.Shutdown();
  ShutdownGpuSort();
  DestroyReadbackPbo();
  DestroyGpuOpaqueEmit(EmitState);
  Ready = false;
}

void UGpuMeshPipeline::EnsureReadbackPbo()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
#else
  if (ReadbackPbos[0] != 0)
  {
    return;
  }
  ReadbackStorageIdentity_ = std::make_shared<const uint8_t>(0);
  const GLsizeiptr bytes =
      kReadbackQuadsOffset +
      static_cast<GLsizeiptr>(UGpuMeshSlotAllocator::kMaxQuadsPerSlot *
                              sizeof(PackedQuad));
  const bool persistent_mapping_supported =
      GLEW_ARB_buffer_storage == GL_TRUE && glBufferStorage != nullptr;
  int persistent_mapped_count = 0;
  for (int i = 0; i < kReadbackRing; ++i)
  {
    glGenBuffers(1, &ReadbackPbos[i]);
    glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[i]);
    if (persistent_mapping_supported)
    {
      constexpr GLbitfield kPersistentReadbackFlags =
          GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT |
          GL_CLIENT_STORAGE_BIT;
      glBufferStorage(GL_COPY_WRITE_BUFFER, bytes, nullptr,
                      kPersistentReadbackFlags);
      ReadbackMapped[i] = glMapBufferRange(
          GL_COPY_WRITE_BUFFER, 0, bytes,
          GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
      if (ReadbackMapped[i])
      {
        ++persistent_mapped_count;
      }
      else
      {
        // Immutable storage cannot be reallocated. Replace this slot with a
        // mutable PBO so mapping failure does not disable GPU meshing.
        glDeleteBuffers(1, &ReadbackPbos[i]);
        glGenBuffers(1, &ReadbackPbos[i]);
        glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[i]);
        glBufferData(GL_COPY_WRITE_BUFFER, bytes, nullptr, GL_STREAM_READ);
      }
    }
    else
    {
      glBufferData(GL_COPY_WRITE_BUFFER, bytes, nullptr, GL_STREAM_READ);
    }
    ReadbackInUse[i] = false;
    glGenBuffers(1, &RectsHoldSsbo[i]);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, RectsHoldSsbo[i]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, kGpuRectsSsboBytes, nullptr,
                 GL_DYNAMIC_DRAW);
  }
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  LOG(INFO) << "[GpuMeshPipeline] persistent readback mapping "
            << persistent_mapped_count << "/" << kReadbackRing
            << " slots (ARB_buffer_storage="
            << (persistent_mapping_supported ? "yes" : "no") << ")";
#endif
}

void UGpuMeshPipeline::DestroyReadbackPbo()
{
  ReadbackStorageIdentity_.reset();
  ReadbackGenerations_.fill(0);
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
#else
  bool boundForUnmap = false;
  for (int i = 0; i < kReadbackRing; ++i)
  {
    if (ReadbackPbos[i])
    {
      if (ReadbackMapped[i])
      {
        glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[i]);
        boundForUnmap = true;
        glUnmapBuffer(GL_COPY_WRITE_BUFFER);
        ReadbackMapped[i] = nullptr;
      }
      glDeleteBuffers(1, &ReadbackPbos[i]);
      ReadbackPbos[i] = 0;
    }
    if (RectsHoldSsbo[i])
    {
      glDeleteBuffers(1, &RectsHoldSsbo[i]);
      RectsHoldSsbo[i] = 0;
    }
    ReadbackInUse[i] = false;
  }
  if (boundForUnmap)
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
#endif
}

int UGpuMeshPipeline::AcquireReadbackSlot(GpuApplyTicket &ticket)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)ticket;
  return -1;
#else
  EnsureReadbackPbo();
  for (int i = 0; i < kReadbackRing; ++i)
  {
    if (!ReadbackInUse[i])
    {
      ReadbackInUse[i] = true;
      ticket.pboIndex = i;
      ticket.readbackKey.Index_ = i;
      ticket.readbackKey.Generation_ = ++ReadbackGenerations_[i];
      ticket.readbackKey.Storage_ = ReadbackStorageIdentity_;
      return i;
    }
  }
  return -1;
#endif
}

bool UGpuMeshPipeline::MatchesReadbackStorage(
    const GpuApplyTicket &ticket) const
{
  return ticket.readbackKey.Storage_ &&
         ticket.readbackKey.Storage_ == ReadbackStorageIdentity_;
}

bool UGpuMeshPipeline::OwnsReadbackSlot(const GpuApplyTicket &ticket) const
{
  const int index = ticket.pboIndex;
  return MatchesReadbackStorage(ticket) && index >= 0 &&
         index < kReadbackRing && ticket.readbackKey.Index_ == index &&
         ReadbackInUse[index] &&
         ReadbackGenerations_[index] == ticket.readbackKey.Generation_;
}

void UGpuMeshPipeline::ReleaseReadbackSlot(GpuApplyTicket &ticket)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  ticket.pboIndex = -1;
#else
  if (OwnsReadbackSlot(ticket))
  {
    ReadbackInUse[ticket.pboIndex] = false;
  }
  ticket.pboIndex = -1;
#endif
}

bool UGpuMeshPipeline::HasFreeReadbackSlot() const
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return false;
#else
  for (int i = 0; i < kReadbackRing; ++i)
  {
    if (!ReadbackInUse[i])
    {
      return true;
    }
  }
  return false;
#endif
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
bool UGpuMeshPipeline::ReadCountersViaPbo(int pbo_index,
                                          std::array<uint32_t, 4> &out_counters)
{
  if (pbo_index < 0 || pbo_index >= kReadbackRing ||
      ReadbackPbos[pbo_index] == 0)
  {
    return false;
  }
  glBindBuffer(GL_COPY_READ_BUFFER, EmitState.CountersSsbo);
  glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[pbo_index]);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                      kReadbackCountersBytes);
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  if (!fence)
  {
    return ReadStorageBytesChecked(EmitState.CountersSsbo, 0,
                                   sizeof(out_counters), out_counters.data());
  }
  const GLenum wait = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT,
                                       8'000'000); // 8ms — was 50ms hitch
  glDeleteSync(fence);
  if (wait == GL_WAIT_FAILED || wait == GL_TIMEOUT_EXPIRED)
  {
    // Do not Map after timeout (can block again). Caller remeshes.
    return false;
  }
  if (ReadbackMapped[pbo_index])
  {
    std::memcpy(out_counters.data(), ReadbackMapped[pbo_index],
                sizeof(out_counters));
    return true;
  }
  glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[pbo_index]);
  void *mapped =
      glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, kReadbackCountersBytes,
                       GL_MAP_READ_BIT);
  if (!mapped)
  {
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    return false;
  }
  std::memcpy(out_counters.data(), mapped, sizeof(out_counters));
  const bool valid = glUnmapBuffer(GL_COPY_WRITE_BUFFER) == GL_TRUE;
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  return valid;
}

bool UGpuMeshPipeline::CopyQuadsToPbo(int pbo_index, uint32_t slot_offset,
                                      uint32_t quad_count, GLsync *out_fence)
{
  if (pbo_index < 0 || pbo_index >= kReadbackRing ||
      ReadbackPbos[pbo_index] == 0)
  {
    return false;
  }
  const GLsizeiptr quad_bytes =
      static_cast<GLsizeiptr>(quad_count * sizeof(PackedQuad));
  const GLintptr slot_byte_off =
      static_cast<GLintptr>(slot_offset * sizeof(PackedQuad));
  glBindBuffer(GL_COPY_READ_BUFFER, Allocator.GetQuadSsbo());
  glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[pbo_index]);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, slot_byte_off,
                      kReadbackQuadsOffset, quad_bytes);
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  if (out_fence)
  {
    if (*out_fence)
    {
      glDeleteSync(*out_fence);
      *out_fence = nullptr;
    }
    *out_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!*out_fence)
      return false;
  }
  return true;
}

UGpuMeshPipeline::GpuFinishStatus
UGpuMeshPipeline::MapQuadsFromPbo(int pbo_index, uint32_t quad_count,
                                  GLsync *inout_fence, uint64_t timeout_ns)
{
  if (pbo_index < 0 || pbo_index >= kReadbackRing ||
      ReadbackPbos[pbo_index] == 0)
  {
    return GpuFinishStatus::Failed;
  }
  if (inout_fence && *inout_fence)
  {
    const GLenum wait =
        glClientWaitSync(*inout_fence, GL_SYNC_FLUSH_COMMANDS_BIT, timeout_ns);
    if (wait == GL_TIMEOUT_EXPIRED)
    {
      return GpuFinishStatus::NotReady;
    }
    glDeleteSync(*inout_fence);
    *inout_fence = nullptr;
    if (wait == GL_WAIT_FAILED)
    {
      return GpuFinishStatus::Failed;
    }
  }
  const GLsizeiptr quad_bytes =
      static_cast<GLsizeiptr>(quad_count * sizeof(PackedQuad));
  ScratchQuads.resize(quad_count);
  if (ReadbackMapped[pbo_index])
  {
    const auto *mapped =
        static_cast<const unsigned char *>(ReadbackMapped[pbo_index]);
    std::memcpy(ScratchQuads.data(), mapped + kReadbackQuadsOffset,
                static_cast<size_t>(quad_bytes));
    return GpuFinishStatus::Ready;
  }
  glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[pbo_index]);
  void *mapped = glMapBufferRange(GL_COPY_WRITE_BUFFER, kReadbackQuadsOffset,
                                  quad_bytes, GL_MAP_READ_BIT);
  if (!mapped)
  {
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    return GpuFinishStatus::Failed;
  }
  std::memcpy(ScratchQuads.data(), mapped, static_cast<size_t>(quad_bytes));
  const bool valid = glUnmapBuffer(GL_COPY_WRITE_BUFFER) == GL_TRUE;
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  return valid ? GpuFinishStatus::Ready : GpuFinishStatus::Failed;
}
#endif

bool UGpuMeshPipeline::PrepareKickInputs(const ChunkMeshSnapshot &snapshot,
                                         UBlockRegistry &registry,
                                         const BlockDefinitionCatalog *catalog,
                                         std::vector<BlockId> &block_palette,
                                         ComputeKickProfile *profile)
{
  using ProfileClock = std::chrono::steady_clock;
  std::vector<uint16_t> block_palette_indices;
  const auto palette_build_start = profile ? ProfileClock::now()
                                           : ProfileClock::time_point{};
  if (!BuildGpuBlockTypePalette(snapshot, block_palette,
                                block_palette_indices))
  {
    return false;
  }
  if (profile)
  {
    profile->palette_build_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - palette_build_start)
            .count();
  }

  const auto cpu_prepare_start = profile ? ProfileClock::now()
                                         : ProfileClock::time_point{};
  auto &occ_words = ScratchOccWords;
  const auto occupancy_pack_start = profile ? ProfileClock::now()
                                            : ProfileClock::time_point{};
  BuildPaddedFaceVisibility(snapshot, registry, catalog, occ_words);
  if (profile)
  {
    profile->occupancy_pack_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - occupancy_pack_start)
            .count();
  }

  const glm::ivec3 origin = snapshot.ChunkOrigin();
  auto &block_words = ScratchBlockWords;
  const auto block_pack_start = profile ? ProfileClock::now()
                                        : ProfileClock::time_point{};
  block_words.assign(kBlockWordCount, 0u);
  for (size_t i = 0; i < block_palette_indices.size(); ++i)
  {
    block_words[i >> 1u] |=
        static_cast<uint32_t>(block_palette_indices[i])
        << (static_cast<unsigned>(i & 1u) * 16u);
  }
  if (profile)
  {
    profile->block_pack_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - block_pack_start)
            .count();
  }

  auto &light_words = ScratchLightWords;
  const auto light_pack_start = profile ? ProfileClock::now()
                                        : ProfileClock::time_point{};
  light_words.assign(kLightWordCount, 0u);
  constexpr int light_halo = ChunkMeshSnapshot::kLightHaloRadius;
  const int light_pad = kGpuLightPad;
  for (int y = -light_halo;
       snapshot.lightInputs == MeshLightInputs::Baked && y < CHUNK_SIZE + light_halo; ++y)
  {
    const bool inside_y = y >= 0 && y < CHUNK_SIZE;
    for (int z = -light_halo; z < CHUNK_SIZE + light_halo; ++z)
    {
      const bool inside_yz = inside_y && z >= 0 && z < CHUNK_SIZE;
      for (int x = -light_halo; x < CHUNK_SIZE + light_halo; ++x)
      {
        const int padded_index =
            ((y + light_halo) * light_pad + (z + light_halo)) * light_pad +
            (x + light_halo);
        uint8_t value = 0u;
        if (inside_yz && x >= 0 && x < CHUNK_SIZE)
        {
          value = snapshot.GetLightPackedLocal({x, y, z});
        }
        else
        {
          value = snapshot.GetLightPacked(origin + glm::ivec3(x, y, z));
        }
        light_words[static_cast<size_t>(padded_index >> 2)] |=
            static_cast<uint32_t>(value)
            << (static_cast<unsigned>(padded_index & 3) * 8u);
      }
    }
  }
  if (profile)
  {
    profile->light_pack_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - light_pack_start)
            .count();
  }

  if (profile)
  {
    profile->cpu_prepare_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - cpu_prepare_start)
            .count();
  }

  return true;
}

bool UGpuMeshPipeline::KickComputePasses(const ChunkMeshSnapshot &snapshot,
                                         UBlockRegistry &registry,
                                         glm::ivec3 coord, int slot_idx,
                                         GpuApplyTicket &out_ticket,
                                         const BlockDefinitionCatalog *catalog,
                                         ComputeKickProfile *profile,
                                         bool *allocation_refused)
{
  if (allocation_refused)
    *allocation_refused = false;
  out_ticket = {};
  out_ticket.slotKey = Allocator.CaptureStagingSlotKey(slot_idx);
  out_ticket.provisionalLightPreview = snapshot.provisionalLightPreview;
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)snapshot;
  (void)registry;
  (void)coord;
  (void)slot_idx;
  (void)catalog;
  (void)profile;
  return false;
#else
  using ProfileClock = std::chrono::steady_clock;
  const auto profile_total_start = profile ? ProfileClock::now()
                                           : ProfileClock::time_point{};
  struct ProfileTotalScope
  {
    ComputeKickProfile *profile;
    ProfileClock::time_point start;
    ~ProfileTotalScope()
    {
      if (profile)
      {
        profile->total_ms +=
            std::chrono::duration<double, std::milli>(ProfileClock::now() -
                                                       start)
                .count();
      }
    }
  } profile_total_scope{profile, profile_total_start};
  if (!HasFreeReadbackSlot())
    return false;

  const auto eligibility_start = profile ? ProfileClock::now()
                                         : ProfileClock::time_point{};
  const bool eligible = catalog
                            ? SnapshotIsGpuExtractEligible(snapshot, catalog)
                            : SnapshotIsGpuExtractEligible(snapshot, registry);
  if (profile)
  {
    profile->eligibility_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - eligibility_start)
            .count();
  }
  if (!eligible || EmitState.PackedEmitProgram == 0)
  {
    return false;
  }

  int pbo_index = -1;
  try
  {
    // All throwing host preparation completes before the readback lease or
    // any GL command. The caller still owns the supplied staging slot.
    std::vector<BlockId> block_palette;
    if (!PrepareKickInputs(snapshot, registry, catalog, block_palette, profile))
      return false;

    const auto readback_slot_start = profile ? ProfileClock::now()
                                             : ProfileClock::time_point{};
    pbo_index = AcquireReadbackSlot(out_ticket);
    if (profile)
    {
      profile->readback_slot_ms +=
          std::chrono::duration<double, std::milli>(
              ProfileClock::now() - readback_slot_start).count();
    }
    if (pbo_index < 0)
      return false;
    out_ticket.blockPalette = std::move(block_palette);
  }
  catch (const std::bad_alloc &)
  {
    if (allocation_refused)
      *allocation_refused = true;
    return false;
  }

  const auto &occ_words = ScratchOccWords;
  const auto &block_words = ScratchBlockWords;
  const auto &light_words = ScratchLightWords;
  const uint32_t volume = static_cast<uint32_t>(CHUNK_VOLUME);
  const uint32_t side = static_cast<uint32_t>(CHUNK_SIZE);

  const auto input_upload_start = profile ? ProfileClock::now()
                                          : ProfileClock::time_point{};
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, EmitState.OccSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(occ_words.size() * sizeof(uint32_t)),
               occ_words.data(), GL_DYNAMIC_DRAW);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, EmitState.MaskSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(volume * sizeof(uint32_t)), nullptr,
               GL_DYNAMIC_DRAW);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, EmitState.BlocksSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(block_words.size() * sizeof(uint32_t)),
               block_words.data(), GL_DYNAMIC_DRAW);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, EmitState.LightsSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER,
               static_cast<GLsizeiptr>(light_words.size() * sizeof(uint32_t)),
               light_words.data(), GL_DYNAMIC_DRAW);
  if (profile)
  {
    profile->input_upload_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - input_upload_start)
            .count();
  }

  const auto mask_dispatch_start = profile ? ProfileClock::now()
                                           : ProfileClock::time_point{};
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, EmitState.OccSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, EmitState.MaskSsbo);
  glUseProgram(EmitState.MaskProgram);
  glUniform1ui(glGetUniformLocation(EmitState.MaskProgram, "volume"), volume);
  glUniform1ui(glGetUniformLocation(EmitState.MaskProgram, "side"), side);
  glUniform1ui(glGetUniformLocation(EmitState.MaskProgram, "pad"),
               static_cast<uint32_t>(kGpuFaceVisibilityPad));
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute((volume + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
  if (profile)
  {
    profile->mask_dispatch_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - mask_dispatch_start)
            .count();
  }

  const std::array<uint32_t, 4> zero_counters{0, 0, 0, 0};
  const auto counter_reset_start = profile ? ProfileClock::now()
                                           : ProfileClock::time_point{};
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, EmitState.CountersSsbo);
  glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero_counters),
               zero_counters.data(), GL_DYNAMIC_DRAW);
  if (profile)
  {
    profile->counter_reset_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - counter_reset_start)
            .count();
  }
  const GLuint rects_ssbo = RectsHoldSsbo[pbo_index] != 0
                                ? RectsHoldSsbo[pbo_index]
                                : EmitState.RectsSsbo;
  const auto greedy_dispatch_start = profile ? ProfileClock::now()
                                              : ProfileClock::time_point{};
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, EmitState.MaskSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, EmitState.BlocksSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, EmitState.LightsSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, rects_ssbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, EmitState.CountersSsbo);
  glUseProgram(EmitState.GreedyProgram);
  glUniform1ui(glGetUniformLocation(EmitState.GreedyProgram, "bakedLight"),
               snapshot.lightInputs == MeshLightInputs::Baked ? 1u : 0u);
  glUniform1ui(glGetUniformLocation(EmitState.GreedyProgram, "side"), side);
  glUniform1ui(glGetUniformLocation(EmitState.GreedyProgram, "lightPad"),
               static_cast<uint32_t>(kGpuLightPad));
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute(102u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
  if (profile)
  {
    profile->greedy_dispatch_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - greedy_dispatch_start)
            .count();
  }

  // Async counter poll (D3): copy+fence without ClientWait — TryComplete later.
  const auto counter_copy_start = profile ? ProfileClock::now()
                                           : ProfileClock::time_point{};
  glBindBuffer(GL_COPY_READ_BUFFER, EmitState.CountersSsbo);
  glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[pbo_index]);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                      kReadbackCountersBytes);
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  GLsync counter_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  glUseProgram(0);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  if (profile)
  {
    profile->counter_copy_submit_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - counter_copy_start)
            .count();
  }
  if (!counter_fence)
  {
    // Fallback: sync read path.
    std::array<uint32_t, 4> counters{};
    if (!ReadCountersViaPbo(pbo_index, counters))
    {
      out_ticket.pboIndex = pbo_index;
      ReleaseReadbackSlot(out_ticket);
      return false;
    }
    // Re-enter emit via fake awaiting path completed inline below.
    out_ticket.slotIndex = slot_idx;
    out_ticket.coord = coord;
    out_ticket.pboIndex = pbo_index;
    out_ticket.valid = true;
    out_ticket.awaitingCounters = false;
    out_ticket.quadCount = counters[0];
    if (counters[0] == 0)
    {
      Allocator.SetSlotQuadCount(slot_idx, 0);
      ReleaseReadbackSlot(out_ticket);
      return true;
    }
    // Fall through to packed emit with known count — use sync helper body.
    // (Rare path: no fence support.)
    const uint32_t rect_count = counters[0];
    if (rect_count > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
    {
      ReleaseReadbackSlot(out_ticket);
      return false;
    }
    const GpuMeshSlot *slot = Allocator.GetSlotByIndex(slot_idx);
    if (!slot)
    {
      ReleaseReadbackSlot(out_ticket);
      return false;
    }
    const uint32_t slot_offset = slot->OffsetQuads;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, rects_ssbo);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, Allocator.GetQuadSsbo(),
                      static_cast<GLintptr>(slot_offset * sizeof(PackedQuad)),
                      static_cast<GLsizeiptr>(rect_count * sizeof(PackedQuad)));
    glUseProgram(EmitState.PackedEmitProgram);
    glUniform1ui(glGetUniformLocation(EmitState.PackedEmitProgram, "numRects"),
                 rect_count);
    glUniform1ui(
        glGetUniformLocation(EmitState.PackedEmitProgram, "lightPreview"),
        out_ticket.provisionalLightPreview ? 1u : 0u);
    GeometryWorkObservation::NoteGpuGeometryDispatch();
    glDispatchCompute((rect_count + 63u) / 64u, 1, 1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                    GL_BUFFER_UPDATE_BARRIER_BIT);
    glUseProgram(0);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    Allocator.SetSlotQuadCount(slot_idx, rect_count);
    GLsync fence = nullptr;
    if (!CopyQuadsToPbo(pbo_index, slot_offset, rect_count, &fence))
    {
      ReleaseReadbackSlot(out_ticket);
      out_ticket.valid = false;
      return false;
    }
    out_ticket.quadCount = rect_count;
    out_ticket.slotOffsetQuads = slot_offset;
    out_ticket.fence = fence;
    return true;
  }

  out_ticket.slotIndex = slot_idx;
  out_ticket.coord = coord;
  out_ticket.pboIndex = pbo_index;
  out_ticket.fence = counter_fence;
  out_ticket.awaitingCounters = true;
  out_ticket.valid = true;
  out_ticket.quadCount = 0;
  out_ticket.provisionalLightPreview = snapshot.provisionalLightPreview;
  return true;
#endif
}

UGpuMeshPipeline::GpuFinishStatus UGpuMeshPipeline::TryCompleteCountersAndEmit(
    GpuApplyTicket &ticket, UBlockRegistry &registry, uint64_t timeout_ns,
    CounterEmitProfile *profile)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)ticket;
  (void)registry;
  (void)timeout_ns;
  (void)profile;
  return GpuFinishStatus::Failed;
#else
  if ((ticket.pboIndex >= 0 && !OwnsReadbackSlot(ticket)) ||
      !Allocator.OwnsStagingSlot(ticket.slotKey))
    return GpuFinishStatus::Failed;
  if (!ticket.valid || !ticket.awaitingCounters)
  {
    return ticket.valid ? GpuFinishStatus::Ready : GpuFinishStatus::Failed;
  }
  if (!ticket.fence)
  {
    ticket.awaitingCounters = false;
    return GpuFinishStatus::Failed;
  }
  using ProfileClock = std::chrono::steady_clock;
  const auto fence_wait_start = profile ? ProfileClock::now()
                                        : ProfileClock::time_point{};
  const GLenum wait =
      glClientWaitSync(ticket.fence, GL_SYNC_FLUSH_COMMANDS_BIT, timeout_ns);
  if (profile)
  {
    profile->fence_wait_ms += std::chrono::duration<double, std::milli>(
                                  ProfileClock::now() - fence_wait_start)
                                  .count();
  }
  if (wait == GL_TIMEOUT_EXPIRED)
  {
    return GpuFinishStatus::NotReady;
  }
  if (wait == GL_WAIT_FAILED)
  {
    glDeleteSync(ticket.fence);
    ticket.fence = nullptr;
    ReleaseReadbackSlot(ticket);
    ticket.awaitingCounters = false;
    ticket.valid = false;
    return GpuFinishStatus::Failed;
  }
  glDeleteSync(ticket.fence);
  ticket.fence = nullptr;

  std::array<uint32_t, 4> counters{};
  const auto counter_readback_start = profile ? ProfileClock::now()
                                              : ProfileClock::time_point{};
  if (ReadbackMapped[ticket.pboIndex])
  {
    std::memcpy(counters.data(), ReadbackMapped[ticket.pboIndex],
                sizeof(counters));
  }
  else
  {
    glBindBuffer(GL_COPY_WRITE_BUFFER, ReadbackPbos[ticket.pboIndex]);
    void *mapped =
        glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, kReadbackCountersBytes,
                         GL_MAP_READ_BIT);
    if (!mapped)
    {
      if (profile)
      {
        profile->counter_readback_ms +=
            std::chrono::duration<double, std::milli>(
                ProfileClock::now() - counter_readback_start)
                .count();
      }
      glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
      ReleaseReadbackSlot(ticket);
      ticket.awaitingCounters = false;
      ticket.valid = false;
      return GpuFinishStatus::Failed;
    }
    std::memcpy(counters.data(), mapped, sizeof(counters));
    const bool valid = glUnmapBuffer(GL_COPY_WRITE_BUFFER) == GL_TRUE;
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    if (!valid)
    {
      ReleaseReadbackSlot(ticket);
      ticket.awaitingCounters = false;
      ticket.valid = false;
      return GpuFinishStatus::Failed;
    }
  }
  if (profile)
  {
    profile->counter_readback_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - counter_readback_start)
            .count();
  }

  ticket.awaitingCounters = false;
  const uint32_t rect_count = counters[0];
  if (rect_count == 0)
  {
    Allocator.SetSlotQuadCount(ticket.slotIndex, 0);
    ticket.quadCount = 0;
    ReleaseReadbackSlot(ticket);
    return GpuFinishStatus::Ready;
  }
  if (rect_count > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
  {
    LOG(WARNING) << "[GpuMeshPipeline] rect overflow " << rect_count;
    ReleaseReadbackSlot(ticket);
    ticket.valid = false;
    return GpuFinishStatus::Failed;
  }
  const GpuMeshSlot *slot = Allocator.GetSlotByIndex(ticket.slotIndex);
  if (!slot)
  {
    ReleaseReadbackSlot(ticket);
    ticket.valid = false;
    return GpuFinishStatus::Failed;
  }
  const uint32_t slot_offset = slot->OffsetQuads;
  const GLuint rects_ssbo =
      (ticket.pboIndex >= 0 && ticket.pboIndex < kReadbackRing &&
       RectsHoldSsbo[ticket.pboIndex] != 0)
          ? RectsHoldSsbo[ticket.pboIndex]
          : EmitState.RectsSsbo;
  const auto packed_emit_start = profile ? ProfileClock::now()
                                         : ProfileClock::time_point{};
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, rects_ssbo);
  glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, Allocator.GetQuadSsbo(),
                    static_cast<GLintptr>(slot_offset * sizeof(PackedQuad)),
                    static_cast<GLsizeiptr>(rect_count * sizeof(PackedQuad)));
  glUseProgram(EmitState.PackedEmitProgram);
  glUniform1ui(glGetUniformLocation(EmitState.PackedEmitProgram, "numRects"),
               rect_count);
  glUniform1ui(
      glGetUniformLocation(EmitState.PackedEmitProgram, "lightPreview"),
      ticket.provisionalLightPreview ? 1u : 0u);
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute((rect_count + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
  glUseProgram(0);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  if (profile)
  {
    profile->packed_emit_ms += std::chrono::duration<double, std::milli>(
                                   ProfileClock::now() - packed_emit_start)
                                   .count();
  }
  Allocator.SetSlotQuadCount(ticket.slotIndex, rect_count);
  GLsync fence = nullptr;
  const auto quad_copy_start = profile ? ProfileClock::now()
                                       : ProfileClock::time_point{};
  if (!CopyQuadsToPbo(ticket.pboIndex, slot_offset, rect_count, &fence))
  {
    if (profile)
    {
      profile->quad_readback_copy_ms +=
          std::chrono::duration<double, std::milli>(
              ProfileClock::now() - quad_copy_start)
              .count();
    }
    ReleaseReadbackSlot(ticket);
    ticket.valid = false;
    return GpuFinishStatus::Failed;
  }
  if (profile)
  {
    profile->quad_readback_copy_ms +=
        std::chrono::duration<double, std::milli>(
            ProfileClock::now() - quad_copy_start)
            .count();
  }
  ticket.quadCount = rect_count;
  ticket.slotOffsetQuads = slot_offset;
  ticket.fence = fence;
  (void)registry;
  return GpuFinishStatus::Ready;
#endif
}

UGpuMeshPipeline::GpuFinishStatus UGpuMeshPipeline::TryFinishComputePasses(
    GpuApplyTicket &ticket, UBlockRegistry &registry, uint32_t &out_quad_count,
    std::vector<GpuBlockDrawRange> *out_ranges, bool *out_has_dark_face,
    bool *out_has_lit_drawable_face, uint64_t timeout_ns,
    packed_host_phase::RangeKind *observed_range_kind)
{
  if (observed_range_kind)
    *observed_range_kind = packed_host_phase::RangeKind::None;
  out_quad_count = 0;
  if (out_ranges)
  {
    out_ranges->clear();
  }
  if (out_has_dark_face)
  {
    *out_has_dark_face = false;
  }
  if (out_has_lit_drawable_face)
  {
    *out_has_lit_drawable_face = false;
  }
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)ticket;
  (void)registry;
  (void)timeout_ns;
  return GpuFinishStatus::Failed;
#else
  if ((ticket.pboIndex >= 0 && !OwnsReadbackSlot(ticket)) ||
      !Allocator.OwnsStagingSlot(ticket.slotKey))
    return GpuFinishStatus::Failed;
  if (!ticket.valid)
  {
    return GpuFinishStatus::Failed;
  }
  out_quad_count = ticket.quadCount;
  if (ticket.quadCount == 0)
  {
    if (ticket.fence)
    {
      glDeleteSync(ticket.fence);
      ticket.fence = nullptr;
    }
    ReleaseReadbackSlot(ticket);
    return GpuFinishStatus::Ready;
  }

  // GPU hist+scatter: default off (AMD atomics / emerge risk). Opt-in only via
  // CUBATARIUM_GPU_OPAQUE_SORT=1 — no auto PreferGpuOpaqueCountingSort.
  static const uint32_t kGpuSortMinQuads = []() -> uint32_t {
    const char *env = std::getenv("CUBATARIUM_GPU_OPAQUE_SORT");
    if (env && env[0] == '1' && env[1] == '\0')
    {
      return 256u;
    }
    return UGpuMeshSlotAllocator::kMaxQuadsPerSlot + 1u;
  }();
  const auto defer_range_allocation = [&] {
    if (out_ranges)
      std::vector<GpuBlockDrawRange>().swap(*out_ranges);
    out_quad_count = 0;
    return GpuFinishStatus::AllocationDeferred;
  };
  bool sorted_gpu = false;
  try
  {
    if (observed_range_kind && ticket.quadCount >= kGpuSortMinQuads)
      *observed_range_kind = packed_host_phase::RangeKind::Histogram;
    sorted_gpu = ticket.quadCount >= kGpuSortMinQuads &&
        GpuSortSlotQuads(ticket.slotOffsetQuads, ticket.quadCount, registry,
                         ticket.blockPalette, out_ranges, out_has_dark_face,
                         out_has_lit_drawable_face);
  }
  catch (const std::bad_alloc &)
  {
    return defer_range_allocation();
  }
  if (sorted_gpu)
  {
    if (ticket.fence)
    {
      glDeleteSync(ticket.fence);
      ticket.fence = nullptr;
    }
    ReleaseReadbackSlot(ticket);
    return GpuFinishStatus::Ready;
  }

  const GpuFinishStatus map_st = MapQuadsFromPbo(
      ticket.pboIndex, ticket.quadCount, &ticket.fence, timeout_ns);
  if (map_st == GpuFinishStatus::NotReady)
  {
    return GpuFinishStatus::NotReady;
  }
  if (map_st == GpuFinishStatus::Failed)
  {
    // Fallback: direct SSBO readback if PBO map failed.
    ScratchQuads.resize(ticket.quadCount);
    if (!ReadStorageBytesChecked(
        Allocator.GetQuadSsbo(),
        static_cast<GLintptr>(ticket.slotOffsetQuads * sizeof(PackedQuad)),
        static_cast<GLsizeiptr>(ScratchQuads.size() * sizeof(PackedQuad)),
        ScratchQuads.data()))
    {
      ScratchQuads.clear();
      out_quad_count = 0;
      return GpuFinishStatus::Failed;
    }
  }
  bool valid_ranges = false;
  try
  {
    if (observed_range_kind)
      *observed_range_kind = packed_host_phase::RangeKind::Ordinary;
    valid_ranges = BuildRunLengthRangesFromUnsorted(
        ScratchQuads, registry, ticket.blockPalette, out_ranges,
        out_has_dark_face, out_has_lit_drawable_face);
  }
  catch (const std::bad_alloc &)
  {
    return defer_range_allocation();
  }
  if (!valid_ranges)
  {
    LOG(ERROR) << "[GpuMeshPipeline] packed quad references invalid block "
                  "palette index; rejecting GPU mesh coord=("
               << ticket.coord.x << "," << ticket.coord.y << ","
               << ticket.coord.z << ")";
    return GpuFinishStatus::Failed;
  }
  ReleaseReadbackSlot(ticket);
  return GpuFinishStatus::Ready;
#endif
}

bool UGpuMeshPipeline::FinishComputePasses(
    GpuApplyTicket &ticket, UBlockRegistry &registry, uint32_t &out_quad_count,
    std::vector<GpuBlockDrawRange> *out_ranges, bool *out_has_dark_face,
    bool *out_has_lit_drawable_face)
{
  return TryFinishComputePasses(ticket, registry, out_quad_count, out_ranges,
                                out_has_dark_face,
                                out_has_lit_drawable_face,
                                /*timeout_ns=*/100'000'000) ==
         GpuFinishStatus::Ready;
}

bool UGpuMeshPipeline::RunComputePasses(const ChunkMeshSnapshot &snapshot,
                                        UBlockRegistry &registry,
                                        glm::ivec3 coord, int slot_idx,
                                        uint32_t &out_quad_count,
                                        std::vector<GpuBlockDrawRange> *out_ranges,
                                        bool *out_has_dark_face,
                                        bool *out_has_lit_drawable_face)
{
  GpuApplyTicket ticket;
  struct LocalReadback
  {
    UGpuMeshPipeline &pipeline;
    GpuApplyTicket &ticket;
    ~LocalReadback()
    {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      if (ticket.fence && pipeline.MatchesReadbackStorage(ticket))
        glDeleteSync(ticket.fence);
#endif
      pipeline.ReleaseReadbackSlot(ticket);
    }
  } readback{*this, ticket};
  try
  {
    if (KickComputePasses(snapshot, registry, coord, slot_idx, ticket) &&
        (!ticket.awaitingCounters ||
         TryCompleteCountersAndEmit(ticket, registry, /*timeout_ns=*/100'000'000) ==
             GpuFinishStatus::Ready) &&
        FinishComputePasses(ticket, registry, out_quad_count, out_ranges,
                            out_has_dark_face, out_has_lit_drawable_face))
      return true;
  }
  catch (const std::bad_alloc &)
  {
    // An incomplete draw-range allocation cannot publish this staging slot.
  }
  out_quad_count = 0;
  return false;
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
bool UGpuMeshPipeline::GpuSortSlotQuads(
    uint32_t slot_offset, uint32_t num_quads, UBlockRegistry &registry,
    const std::vector<BlockId> &block_palette,
    std::vector<GpuBlockDrawRange> *out_ranges, bool *out_has_dark_face,
    bool *out_has_lit_drawable_face)
{
  if (!SortHistProgram || !SortScatterProgram || num_quads == 0)
  {
    return false;
  }

  const GLsizeiptr quad_bytes =
      static_cast<GLsizeiptr>(num_quads * sizeof(PackedQuad));
  const GLintptr slot_byte_off =
      static_cast<GLintptr>(slot_offset * sizeof(PackedQuad));

  std::array<uint32_t, kSortCountsWords> counts{};
  std::array<uint32_t, kBlockTypeBuckets> offsets{};
  {
    // A deferred range build must leave the caller bindings and the original
    // staging bytes intact. Scatter starts only after this prefix succeeds.
    const ComputeBufferBindings<2> restore;
    const std::array<uint32_t, kSortCountsWords> zero_counts{};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, SortCountsSsbo);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero_counts),
                    zero_counts.data());

    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, Allocator.GetQuadSsbo(),
                      slot_byte_off, quad_bytes);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, SortCountsSsbo);
    glUseProgram(SortHistProgram);
    glUniform1ui(glGetUniformLocation(SortHistProgram, "numQuads"), num_quads);
    GeometryWorkObservation::NoteGpuGeometryDispatch();
    glDispatchCompute((num_quads + 63u) / 64u, 1, 1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

    // Read only the histogram and two surface flags.
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(counts), counts.data());
    uint32_t total = 0;
    for (size_t b = 0; b < kBlockTypeBuckets; ++b)
    {
      offsets[b] = total;
      total += counts[b];
    }
    if (total != num_quads)
    {
      LOG(WARNING) << "[GpuMeshPipeline] sort hist total " << total
                   << " != numQuads " << num_quads;
      return false;
    }
    if (!BuildRangesFromHistogram(counts.data(), offsets.data(), registry,
                                  block_palette, out_ranges))
    {
      LOG(ERROR) << "[GpuMeshPipeline] GPU histogram references invalid block "
                    "palette index";
      return false;
    }
  }
  if (out_has_dark_face)
  {
    *out_has_dark_face = counts[kDarkFaceFlagIndex] != 0;
  }
  if (out_has_lit_drawable_face)
  {
    *out_has_lit_drawable_face = counts[kLitFaceFlagIndex] != 0;
  }

  glBindBuffer(GL_SHADER_STORAGE_BUFFER, SortOffsetsSsbo);
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(offsets), offsets.data());

  glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, Allocator.GetQuadSsbo(),
                    slot_byte_off, quad_bytes);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, SortOffsetsSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, SortScratchSsbo);
  glUseProgram(SortScatterProgram);
  glUniform1ui(glGetUniformLocation(SortScatterProgram, "numQuads"), num_quads);
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute((num_quads + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

  glBindBuffer(GL_COPY_READ_BUFFER, SortScratchSsbo);
  glBindBuffer(GL_COPY_WRITE_BUFFER, Allocator.GetQuadSsbo());
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0,
                      slot_byte_off, quad_bytes);
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
  glUseProgram(0);
  return true;
}
#endif

bool UGpuMeshPipeline::ProcessSnapshot(const ChunkMeshSnapshot &snapshot,
                                       UBlockRegistry &registry,
                                       GpuMeshProcessResult &out_result)
{
  out_result = {};
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)snapshot;
  (void)registry;
  return false;
#else
  if (!Ready)
  {
    return false;
  }
  if (!SnapshotIsGpuExtractEligible(snapshot, registry))
  {
    return false;
  }

  const glm::ivec3 coord = snapshot.coord;
  const bool has_transparent = ChunkHasTransparentOrCutout(snapshot, registry);
  // Staging: never overwrite a live ChunkToSlot mesh during compute. Dark /
  // failed commit frees only the staging index (manual 213543 opaque collapse).
  const int slot_idx = Allocator.AllocateStagingSlot(has_transparent);
  if (slot_idx < 0)
  {
    return false;
  }
  const auto staging = Allocator.CaptureStagingSlotKey(slot_idx);

  uint32_t quad_count = 0;
  if (!RunComputePasses(snapshot, registry, coord, slot_idx, quad_count,
                        &out_result.blockRanges,
                        &out_result.hasFullyDarkFace,
                        &out_result.hasLitDrawableFace))
  {
    Allocator.ReleaseStagingSlot(staging);
    out_result = {};
    return false;
  }

  out_result.success = true;
  out_result.slotIndex = slot_idx;
  out_result.slotKey = staging;
  out_result.quadCount = quad_count;
  out_result.transparent = has_transparent;
  out_result.provisionalLightPreview = snapshot.provisionalLightPreview;
  return true;
#endif
}

void UGpuMeshPipeline::FreeChunk(glm::ivec3 chunk_coord)
{
  Allocator.FreeSlot(chunk_coord);
}

bool UGpuMeshPipeline::HasGpuMesh(glm::ivec3 chunk_coord) const
{
  if (!Ready)
  {
    return false;
  }
  const GpuMeshSlot *slot = Allocator.GetSlot(chunk_coord);
  return slot && slot->QuadCount > 0;
}

} // namespace cutum
