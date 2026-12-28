#pragma once

#include "Core/Memory/NameStorageSource.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Mesh/GpuMeshSlotAllocator.h"
#include "Render/Mesh/GpuPackedMeshTypes.h"
#include "Render/Mesh/GpuPackedHostPhase.h"
#include "Render/Mesh/PackedQuad.h"
#include "Gpu/GlIncludes.h"
#include "Blocks/BlockRegistry.h"
#include <array>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace cutum
{

struct BlockDefinitionCatalog;

/// Full GPU mesh pipeline: snapshot upload → mask → greedy → packed emit → SSBO slot.
/// Replaces the CPU vertex readback path in GPF1 for eligible chunks.
/// Non-eligible chunks and cross instances continue through the CPU path.
class UGpuMeshPipeline
{
public:
  UGpuMeshPipeline() = default;
  ~UGpuMeshPipeline();
  UGpuMeshPipeline(const UGpuMeshPipeline &) = delete;
  UGpuMeshPipeline &operator=(const UGpuMeshPipeline &) = delete;

  static constexpr uint32_t kDefaultMaxSlots = 2048;
  static constexpr int kReadbackRing = 8;

  bool Init(uint32_t max_slots = kDefaultMaxSlots);
  // Release storage on the owning render context. Windows rejects a request
  // from a different current context, where numeric GL names can collide.
  void Shutdown();
  bool IsReady() const { return Ready; }

  /// Process one snapshot synchronously (main thread, GL context required).
  bool ProcessSnapshot(const ChunkMeshSnapshot &snapshot,
                       UBlockRegistry &registry,
                       GpuMeshProcessResult &out_result);

  /// Kick upload+compute into ring PBO; counters polled async (Dispatched).
  /// Rects live in per-slot RectsHoldSsbo so up to kReadbackRing Dispatched
  /// can coexist without serializing Kick on shared EmitState.RectsSsbo.
  class ReadbackSlotKey
  {
  public:
    int Index() const { return Index_; }
    uint64_t Generation() const { return Generation_; }

  private:
    friend class UGpuMeshPipeline;
    int Index_{-1};
    uint64_t Generation_{0};
    std::shared_ptr<const uint8_t> Storage_;
  };
  struct GpuApplyTicket
  {
    int slotIndex{-1};
    GpuStagingSlotKey slotKey;
    glm::ivec3 coord{0};
    uint32_t quadCount{0};
    uint32_t slotOffsetQuads{0};
    GLsync fence{nullptr};
    int pboIndex{-1};
    ReadbackSlotKey readbackKey;
    bool valid{false};
    /// True after greedy dispatch until counters mapped + packed emit done.
    bool awaitingCounters{false};
    /// Carry first-mesh presentation state through asynchronous packed emit.
    bool provisionalLightPreview{false};
    /// Compact GPU block types are indices into this full BlockId table.
    std::vector<BlockId> blockPalette;
  };
  struct ComputeKickProfile
  {
    double total_ms{0.0};
    double eligibility_ms{0.0};
    double palette_build_ms{0.0};
    double readback_slot_ms{0.0};
    double cpu_prepare_ms{0.0};
    double occupancy_pack_ms{0.0};
    double block_pack_ms{0.0};
    double light_pack_ms{0.0};
    double input_upload_ms{0.0};
    double mask_dispatch_ms{0.0};
    double counter_reset_ms{0.0};
    double greedy_dispatch_ms{0.0};
    double counter_copy_submit_ms{0.0};
  };
  /// Submit occupancy/mask/greedy work; optional sampled substage timings.
  bool KickComputePasses(const ChunkMeshSnapshot &snapshot,
                         UBlockRegistry &registry, glm::ivec3 coord,
                         int slot_idx, GpuApplyTicket &out_ticket,
                         const BlockDefinitionCatalog *catalog = nullptr,
                         ComputeKickProfile *profile = nullptr,
                         bool *allocation_refused = nullptr);
  enum class GpuFinishStatus : uint8_t
  {
    Ready = 0,
    NotReady = 1,
    Failed = 2,
    // Draw-range construction ran out of host storage. The staging
    // key and PBO lease remain, and the candidate can be polled again.
    AllocationDeferred = 3,
  };
  struct OrdinaryRangeStorage
  {
    NameStorageEnvelope reallocation_peak;
    NameStorageEnvelope retained_capacity;
  };
  // Fresh cache output on the pinned MSVC profile. Caller-supplied retained
  // output capacity and the optional histogram path have separate bounds.
  static OrdinaryRangeStorage OrdinaryRangeStorageUpper(size_t quad_count) noexcept;
  // Fresh cache output on the same profile. Valid occupied histogram bins
  // exclude the AIR palette index.
  static OrdinaryRangeStorage HistogramRangeStorageUpper(size_t nonair_bins) noexcept;
  packed_host_phase::Pipeline InspectPackedHostPipeline() const noexcept;
  static packed_host_phase::Palette InspectPackedHostPalette(const GpuApplyTicket &ticket) noexcept;
  struct CounterEmitProfile
  {
    double fence_wait_ms{0.0};
    double counter_readback_ms{0.0};
    double packed_emit_ms{0.0};
    double quad_readback_copy_ms{0.0};
  };
  /// Poll counter fence (timeout_ns=0), map, packed emit, CopyQuads fence.
  GpuFinishStatus TryCompleteCountersAndEmit(GpuApplyTicket &ticket,
                                            UBlockRegistry &registry,
                                            uint64_t timeout_ns,
                                            CounterEmitProfile *profile = nullptr);
  /// Finish optional GPU histogram sort or poll/map the PBO for RLE ranges.
  GpuFinishStatus TryFinishComputePasses(
      GpuApplyTicket &ticket, UBlockRegistry &registry, uint32_t &out_quad_count,
      std::vector<GpuBlockDrawRange> *out_ranges, bool *out_has_dark_face,
      bool *out_has_lit_drawable_face, uint64_t timeout_ns,
      packed_host_phase::RangeKind *observed_range_kind = nullptr);
  /// Blocking Finish (up to 100ms) for sync ProcessSnapshot path.
  bool FinishComputePasses(GpuApplyTicket &ticket, UBlockRegistry &registry,
                           uint32_t &out_quad_count,
                           std::vector<GpuBlockDrawRange> *out_ranges,
                           bool *out_has_dark_face,
                           bool *out_has_lit_drawable_face);

  /// Free ring PBO held by ticket (CancelOutside / fail paths).
  void ReleaseReadbackSlot(GpuApplyTicket &ticket);
  bool MatchesReadbackStorage(const GpuApplyTicket &ticket) const;
  bool OwnsReadbackSlot(const GpuApplyTicket &ticket) const;
  bool HasFreeReadbackSlot() const;

  void FreeChunk(glm::ivec3 chunk_coord);

  bool HasGpuMesh(glm::ivec3 chunk_coord) const;

  UGpuMeshSlotAllocator &GetAllocator() { return Allocator; }
  const UGpuMeshSlotAllocator &GetAllocator() const { return Allocator; }
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;

private:
  bool PrepareKickInputs(const ChunkMeshSnapshot &snapshot,
                         UBlockRegistry &registry,
                         const BlockDefinitionCatalog *catalog,
                         std::vector<BlockId> &block_palette,
                         ComputeKickProfile *profile);
  bool RunComputePasses(const ChunkMeshSnapshot &snapshot,
                        UBlockRegistry &registry, glm::ivec3 coord,
                        int slot_idx, uint32_t &out_quad_count,
                        std::vector<GpuBlockDrawRange> *out_ranges = nullptr,
                        bool *out_has_dark_face = nullptr,
                        bool *out_has_lit_drawable_face = nullptr);

  /// GPU counting-sort in-slot; downloads histogram only (not full quads).
  bool GpuSortSlotQuads(uint32_t slot_offset, uint32_t num_quads,
                        UBlockRegistry &registry,
                        const std::vector<BlockId> &block_palette,
                        std::vector<GpuBlockDrawRange> *out_ranges,
                        bool *out_has_dark_face,
                        bool *out_has_lit_drawable_face);

  void ShutdownGpuSort();
  void EnsureReadbackPbo();
  void DestroyReadbackPbo();
  int AcquireReadbackSlot(GpuApplyTicket &ticket);
  friend struct GpuMeshPipelineReadbackTestAccess;
  friend struct GpuPackedKickStorageTestAccess;
  friend struct GpuPackedMutableReadTestAccess;
  bool ReadCountersViaPbo(int pbo_index, std::array<uint32_t, 4> &out_counters);
  bool CopyQuadsToPbo(int pbo_index, uint32_t slot_offset, uint32_t quad_count,
                      GLsync *out_fence);
  /// timeout_ns=0 → poll; fence kept on NotReady (TIMEOUT_EXPIRED).
  GpuFinishStatus MapQuadsFromPbo(int pbo_index, uint32_t quad_count,
                                  GLsync *inout_fence, uint64_t timeout_ns);

  bool Ready{false};
#if defined(_WIN32) && !defined(CUBATARIUM_GLES)
  const void *OwningContext{};
#endif
  GpuGreedyEmitState EmitState;
  UGpuMeshSlotAllocator Allocator;

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  GLuint SortHistProgram{0};
  GLuint SortScatterProgram{0};
  GLint SortHistCountLocation{-1};
  GLint SortScatterCountLocation{-1};
  GLuint SortCountsSsbo{0};  // 1025 uint: hist[1024] + dark flag
  GLuint SortOffsetsSsbo{0}; // 1024 uint exclusive prefix (mutated by scatter)
  GLuint SortScratchSsbo{0}; // kMaxQuadsPerSlot PackedQuads
  /// Ring of pack=counters(16)+PackedQuad[kMaxQuads] — multi in-flight apply.
  GLuint ReadbackPbos[kReadbackRing]{};
  /// Optional persistent CPU view; per-slot fence still governs when bytes are
  /// safe to read. Null entries use the map/unmap fallback.
  void *ReadbackMapped[kReadbackRing]{};
  bool ReadbackInUse[kReadbackRing]{};
  std::array<uint64_t, kReadbackRing> ReadbackGenerations_{};
  std::shared_ptr<const uint8_t> ReadbackStorageIdentity_;
  /// Per-slot greedy rect hold — frees EmitState.RectsSsbo for next Kick.
  GLuint RectsHoldSsbo[kReadbackRing]{};
  static constexpr GLintptr kReadbackCountersBytes = 16;
  static constexpr GLintptr kReadbackQuadsOffset = 16;
#endif

  /// CPU fallback when GPU sort programs unavailable.
  std::vector<PackedQuad> ScratchQuads;
  std::vector<PackedQuad> ScratchQuadsSorted;
  /// Reused CPU staging words; KickComputePasses is render-thread serialized.
  std::vector<uint32_t> ScratchOccWords;
  std::vector<uint32_t> ScratchBlockWords;
  std::vector<uint32_t> ScratchLightWords;
};

} // namespace cutum
