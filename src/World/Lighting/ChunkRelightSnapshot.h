#pragma once

#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkInputStamp.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/GpuLightTransport.h"
#include "World/Lighting/RelightContentCertificate.h"
#include "World/Lighting/RelightCaptureInputDomain.h"
#include "World/Lighting/RelightRequestAdmission.h"
#include "World/Lighting/SectionLightVolume.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/WorldVerticalProfile.h"
#include "World/Streaming/WorkToken.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <glm/glm.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UBlockRegistry;
// Process totals for completed nonempty snapshots, independent of mesh backend.
struct RelightTransportTotals
{
  uint64_t cpu, gpu, cpu_fallback;
};
RelightTransportTotals ReadRelightTransportTotals() noexcept;
class UBlockWorld;

// Timing belongs to this exact request chain. It is not part of the input
// domain, its content certificate or the equivalence of two requests.
struct RelightRetryTiming
{
  using Clock = std::chrono::steady_clock;
  static constexpr uint8_t InlineAfter = 3;
  Clock::time_point not_before{};
  float last_compute_ms{0};
  uint8_t stale_reads{0};

  void RejectReadSet(Clock::time_point now) noexcept
  {
    if (stale_reads < UINT8_MAX) ++stale_reads;
    // One immediate recapture, then yield to writers for 16, 32 or 64 ms.
    const int delay = stale_reads == 1 ? 0 : stale_reads == 2 ? 16 :
                      stale_reads == 3 ? 32 : 64;
    not_before = now + std::chrono::milliseconds(delay);
  }

  bool FitsInline(Clock::time_point now, Clock::time_point deadline) const noexcept
  {
    // Recheck after capture. Allow for runtime variation and publication.
    return stale_reads >= InlineAfter && now >= not_before && last_compute_ms > 0 &&
           deadline > now && std::chrono::duration<double, std::milli>(deadline - now).count()
               >= (std::max)(0.5, 1.5 * last_compute_ms + 0.25);
  }
};

struct RelightJobSpec
{
  void AddBackingStorage(StlSourceStorage &out) const noexcept
  {
    out.VectorBacking(block_positions);
    out.VectorBacking(known_air_output_sections);
    out.VectorBacking(light_sample_output_sections);
  }
  std::vector<glm::ivec3> block_positions;
  int min_world_y{0};
  int max_world_y{319};
  bool include_block_light{true};
  bool include_skylight{true};
  int frontier_iterations{2};
  uint64_t job_id{0};
  RelightRetryTiming retry_timing;
  /// False while more Y-bands remain for this column (SoftDefer keeps Pending).
  bool finalize_pending_gate{true};
  /// Renderer-rejected exact slice may remesh before the column gate finalizes.
  bool visible_draw_gate_repair{false};
  /// Write only the center column; neighboring geometry remains read-only.
  bool column_center_only{false};
  /// Explicit demand for AIR fields; does not allocate geometry.
  bool include_known_air_outputs{false};
  /// Terrain ingress writes only its source column and follows its retention.
  /// Explicit edit or preview requests keep their own lifetime.
  bool follows_terrain_column_lifetime{false};
  /// Exact additional AIR consumers for column jobs, including outside the
  /// terrain Y-band. Other empty sections remain read-only; no intermediate
  /// resident section outside that band becomes an output.
  std::vector<glm::ivec3> known_air_output_sections;
  /// Geometry-independent sample targets, resident or proven AIR. Explicit
  /// targets can lie outside the terrain band; intermediate slices stay
  /// read-only.
  std::vector<glm::ivec3> light_sample_output_sections;
  const RelightRequestAdmission &GetAdmission() const noexcept {return Admission;}
private:
  friend class UWorld;
  friend class UAsyncRelightDriver;
  friend class UAsyncRelightBuilder;
  friend class RelightRetryQueue;
  RelightRequestAdmission Admission;
};

struct RelightChunkLightData
{
  glm::ivec3 coord{0};
  std::array<uint8_t, CHUNK_VOLUME> light_packed{};
  /// Same calculation/read-set as the interior; null for legacy raw results.
  std::shared_ptr<const SectionLightVolume> padded_light;
};

/// CheapRemesh C3: skip MarkRelit Dirty when Apply light equals current chunk.
inline bool
PrimaryLightUnchanged(const std::array<uint8_t, CHUNK_VOLUME> &before,
                      const std::array<uint8_t, CHUNK_VOLUME> &after)
{
  return std::memcmp(before.data(), after.data(), CHUNK_VOLUME) == 0;
}

/// FZ2.7-B: after GPU sky seed, skip packed merge when block nibbles match.
inline bool BlockLightUnchanged(const std::array<uint8_t, CHUNK_VOLUME> &before,
                                const std::array<uint8_t, CHUNK_VOLUME> &after)
{
  for (int i = 0; i < CHUNK_VOLUME; ++i)
  {
    if (UnpackBlock(before[static_cast<size_t>(i)]) !=
        UnpackBlock(after[static_cast<size_t>(i)]))
    {
      return false;
    }
  }
  return true;
}

/// Observed solver work; never used as proof of light/input readiness.
struct RelightFloodWork
{
  uint64_t candidate_seeds{0};
  uint64_t queued_seeds{0};
  uint64_t popped_nodes{0};
  uint64_t neighbor_visits{0};
  uint64_t propagated_cells{0};
  uint64_t saturated_tiles{0};
  uint64_t peak_pending_nodes{0};
  uint64_t peak_queue_requested_bytes{0};
};

struct RelightComputeResult
{
  void AddBackingStorage(StlSourceStorage &out) const noexcept
  {
    out.Text(transport_fallback_reason);
    out.VectorBacking(read_set);
    retry_spec.AddBackingStorage(out);
    out.VectorBacking(chunks);
  }
  // Per-result storage. The world census deduplicates shared pointees across
  // its fields and uses AddBackingStorage for the container backing alone.
  void AddOutputStorage(StlSourceStorage &out) const noexcept
  {
    AddBackingStorage(out);
    for (const auto &chunk : chunks)
      if (chunk.padded_light)
        out.SharedObject<SectionLightVolume>();
    if (content_certificate)
      content_certificate->AddStorage(out);
  }
  enum class Transport { Cpu, Gpu, CpuFallback };
  Transport transport{Transport::Cpu};
  GpuLightTransportWork transport_work;
  std::string transport_fallback_reason;
  uint64_t job_id{0};
  uint64_t submitEpoch{0};
  WorkToken work_token{};
  DependencyStamp dependency_stamp{};
  std::vector<ChunkInputStamp> read_set;
  RelightJobSpec retry_spec;
  std::shared_ptr<const BlockDefinitionCatalog> input_catalog;
  WorldVerticalProfile input_profile;
  uint64_t input_lighting_configuration{0};
  bool input_context_captured{false};
  bool inputs_complete{false};
  /// Set from the immutable read set when retaining a calculation context.
  /// Raw result flags never replace validation of the actual input stamps.
  bool retained_inputs_geometry_only{false};
  std::shared_ptr<const RelightContentCertificate> content_certificate;
  int unknown_input_chunks{0};
  std::vector<RelightChunkLightData> chunks;
  bool frontier_unfinished{false};
  bool finalize_pending_gate{true};
  bool visible_draw_gate_repair{false};
  bool include_skylight{true};
  bool include_block_light{true};
  RelightFloodWork sky_flood_work;
  RelightFloodWork block_flood_work;
};

/// Captured geometry, read-set stamps, and scratch light map for a relight job.
struct ChunkRelightSnapshotData
{
  std::unordered_map<glm::ivec3, std::array<BlockId, CHUNK_VOLUME>, IVec3Hash>
      Blocks;
  /// Geometry read-only context above the relight target band. It participates
  /// in skylight occlusion and input validation, but is never relit or applied.
  std::unordered_map<glm::ivec3, std::array<BlockId, CHUNK_VOLUME>, IVec3Hash>
      SkyContextBlocks;
  std::unordered_map<glm::ivec3, std::array<uint8_t, CHUNK_VOLUME>, IVec3Hash>
      Light;
  std::unordered_set<glm::ivec3, IVec3Hash> WriteChunks;
  std::unordered_set<glm::ivec3, IVec3Hash> ComputeChunks;
  std::unordered_set<glm::ivec3, IVec3Hash> KnownGeometry;
  RelightJobSpec Spec;
  RelightCaptureInputDomain AdmittedInputDomain;
  WorkToken CapturedWorkToken{};
  DependencyStamp CapturedDepStamp{};
  std::vector<ChunkInputStamp> ReadSet;
  size_t CaptureTargets{0};
  size_t ImmediateReads{0};
  int CapturedFullChunks{0};
  int CapturedNeighborLightChunks{0};
  int CapturedGeometryHaloChunks{0};
  int CapturedSkyContextChunks{0};
  double SkyContextCaptureMs{0.0};
  int WorldMaxY{0};
  WorldVerticalProfile InputProfile;
  uint64_t InputLightingConfiguration{0};
  bool InputContextCaptured{false};
  std::shared_ptr<const BlockDefinitionCatalog> InputCatalog;
  bool InputCatalogPinned{false};

  const std::array<BlockId, CHUNK_VOLUME> *GeometryData(
      glm::ivec3 coord) const
  {
    const auto main = Blocks.find(coord);
    if (main != Blocks.end())
      return &main->second;
    const auto upper = SkyContextBlocks.find(coord);
    return upper == SkyContextBlocks.end() ? nullptr : &upper->second;
  }
  bool IsKnownGeometry(glm::ivec3 coord) const
  {
    return KnownGeometry.count(coord) != 0;
  }
};

/// Immutable geometry input for relight with a full-section influence halo.
class UChunkRelightSnapshot
{
public:
  struct CaptureDomain
  {
    size_t targets;
    size_t immediate_reads;
    size_t sky_reads;
    size_t stamp_capacity;
  };
  struct ComputeStorageLayout
  {
    size_t materials;
    size_t tile;
    size_t column_node;
    size_t index_node;
  };
  static ComputeStorageLayout GetComputeStorageLayout() noexcept;

  static UChunkRelightSnapshot Capture(const UBlockWorld &world,
                                       const RelightJobSpec &spec);

  /// Explicit write set for synchronous batches; geometry halo remains
  /// read-only.
  static UChunkRelightSnapshot
  CaptureSections(const UBlockWorld &world, const RelightJobSpec &spec,
                  const std::vector<glm::ivec3> &sections);

  /// GPU executor is explicit and caller-thread-owned; async workers omit it.
  /// Failure leaves scratch seeds intact and runs the normal CPU flood.
  RelightComputeResult Compute(const UBlockRegistry &registry,
                               GpuLightTransportExecutor gpu = nullptr);
  const ChunkRelightSnapshotData &GetData() const noexcept { return Data; }
  ChunkRelightSnapshotData &GetDataMutable() noexcept { return Data; }
  // Backing owned by this snapshot at the sampling point. Catalog payload is
  // shared with other engine roots and counted by the catalog census.
  NameStorageEnvelope InspectBackingStorage() const noexcept;
  CaptureDomain InspectCaptureDomain() const noexcept
  {
    return {Data.CaptureTargets, Data.ImmediateReads,
            Data.ReadSet.size() - Data.ImmediateReads, Data.ReadSet.capacity()};
  }
  void SetInputCatalog(std::shared_ptr<const BlockDefinitionCatalog> catalog)
  {
    Data.InputCatalog = std::move(catalog);
    Data.InputCatalogPinned = true;
  }
  uint64_t GetJobId() const { return Data.Spec.job_id; }
  const RelightJobSpec &GetJobSpec() const { return Data.Spec; }
  const RelightCaptureInputDomain &GetAdmittedInputDomain() const noexcept
  {
    return Data.AdmittedInputDomain;
  }
  const WorkToken &GetWorkToken() const { return Data.CapturedWorkToken; }
  const DependencyStamp &GetDependencyStamp() const
  {
    return Data.CapturedDepStamp;
  }
  void SetSubmitContext(WorkToken token, DependencyStamp deps)
  {
    Data.CapturedWorkToken = token;
    Data.CapturedDepStamp = deps;
  }
  int GetCapturedFullChunks() const { return Data.CapturedFullChunks; }
  int GetCapturedNeighborLightChunks() const
  {
    return Data.CapturedNeighborLightChunks;
  }
  int GetCapturedGeometryHaloChunks() const
  {
    return Data.CapturedGeometryHaloChunks;
  }
  int GetCapturedSkyContextChunks() const
  {
    return Data.CapturedSkyContextChunks;
  }
  double GetSkyContextCaptureMs() const { return Data.SkyContextCaptureMs; }
  int GetWorldMaxY() const { return Data.WorldMaxY; }
  int GetWorldMinY() const { return Data.InputProfile.MinY; }

  BlockId GetBlock(glm::ivec3 world_pos) const;
  bool HasChunk(glm::ivec3 chunk_coord) const;
  bool HasComputeChunk(glm::ivec3 chunk_coord) const;
  bool IsKnownGeometry(glm::ivec3 chunk_coord) const;
  const std::array<BlockId, CHUNK_VOLUME> *GeometryData(glm::ivec3 coord) const;
  bool HasLight(glm::ivec3 chunk_coord) const;
  int GetSkyLight(glm::ivec3 world_pos) const;
  int GetBlockLight(glm::ivec3 world_pos) const;
  void WriteSkyLight(glm::ivec3 world_pos, int level);
  void WriteBlockLight(glm::ivec3 world_pos, int level);
  int GetSkyLightLocal(glm::ivec3 chunk_coord, glm::ivec3 local) const;
  int GetBlockLightLocal(glm::ivec3 chunk_coord, glm::ivec3 local) const;
  void ClearChunkLight(glm::ivec3 chunk_coord);
  void SetLightLocal(glm::ivec3 chunk_coord, glm::ivec3 local, int sky,
                     int block_level);

private:
  friend class UAsyncRelightBuilder;
  static UChunkRelightSnapshot
  CaptureImpl(const UBlockWorld &world, const RelightJobSpec &spec,
              const std::vector<glm::ivec3> *sections);
  ChunkRelightSnapshotData Data;
};

} // namespace cutum
