#pragma once

#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Streaming/WorkToken.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/NameStorageSource.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <glm/glm.hpp>

namespace cutum
{

class UBlockWorld;

/// Immutable mesh capture cache (TD-ARCH-015 / main-thread offload Phase 1).
class UMeshCaptureStore
{
public:
  static constexpr size_t kMaxRetainedEntries = 512;
  struct StorageSnapshot
  {
    NameStorageEnvelope backing;
    size_t entries{}, credits{};
  };
  StorageSnapshot InspectStorage() const;
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const
  {for(const auto &entry:Store_)out.MeshSnapshot(entry.second.data);}

  void Invalidate(glm::ivec3 coord);
  void InvalidateAll();
  void BumpWorldEpoch();
  uint64_t WorldEpoch() const { return WorldEpoch_; }
  /// Invalidates captures without changing published world/field ownership.
  bool SetLightInputsPolicy(MeshLightInputs policy);
  MeshLightInputs LightInputsPolicy() const { return LightInputsPolicy_; }
  uint64_t CapturePolicyGeneration() const { return CapturePolicyGeneration_; }
  bool MatchesCaptureOwner(uint64_t world_epoch, uint64_t generation,
                           MeshLightInputs policy) const
  {
    return world_epoch == WorldEpoch_ &&
           generation == CapturePolicyGeneration_ &&
           policy == LightInputsPolicy_;
  }

  std::optional<ChunkMeshSnapshot> TryGet(const UBlockWorld &world,
                                          glm::ivec3 coord,
                                          uint64_t source_revision);

  /// Reserve one capture credit, evicting the least-recently-used cached
  /// snapshot if global snapshot memory is currently full.
  bool TryAcquireSnapshotCredit();

  /// Store capture result. Rejects when `world_epoch` != current epoch (M08).
  /// Optional credit lives until entry eviction (audit R12).
  bool TryCommit(glm::ivec3 coord, uint64_t source_revision,
                 uint64_t world_epoch, ChunkMeshSnapshot snapshot,
                 const DependencyStamp *expected_deps = nullptr,
                 std::unique_ptr<UPipelineCreditGuard> credit = nullptr);
  /// Keep ownership with the caller through validation and slot allocation.
  bool TryCommitRetaining(glm::ivec3 coord, uint64_t source_revision,
                          uint64_t world_epoch, ChunkMeshSnapshot &snapshot,
                          const DependencyStamp *expected_deps,
                          std::unique_ptr<UPipelineCreditGuard> &credit);

  void Commit(glm::ivec3 coord, uint64_t source_revision,
              uint64_t world_epoch, ChunkMeshSnapshot snapshot,
              std::unique_ptr<UPipelineCreditGuard> credit = nullptr);

  /// Capture + commit. Returns nullopt when snapshot memory cannot be admitted.
  std::optional<ChunkMeshSnapshot> CaptureAndStore(const UBlockWorld &world,
                                                   glm::ivec3 coord,
                                                   uint64_t source_revision);

  std::optional<ChunkMeshSnapshot> TakeOrRefresh(
      const UBlockWorld &world, glm::ivec3 coord, uint64_t source_revision,
      int &refresh_budget);

  std::optional<ChunkMeshSnapshot> RefreshIncrementalShell(
      const UBlockWorld &world, glm::ivec3 coord, uint64_t source_revision,
      uint8_t face_mask);

  int LastStoreHitN() const { return LastStoreHitN_; }
  int LastStoreMissN() const { return LastStoreMissN_; }
  void ResetStoreHitCounters()
  {
    LastStoreHitN_ = 0;
    LastStoreMissN_ = 0;
  }

  void SetNeighborVisualDrawableFn(
      ChunkMeshSnapshot::NeighborVisualDrawableFn fn, void *ctx)
  {
    NeighborDrawableFn_ = fn;
    NeighborDrawableCtx_ = ctx;
  }

  size_t Size() const { return Store_.size(); }
  uint64_t StaleEntryEvictions() const { return StaleEntryEvictions_; }
  uint64_t CapacityEvictions() const { return CapacityEvictions_; }
  uint64_t PressureEvictions() const { return PressureEvictions_; }

  ChunkMeshSnapshot::NeighborVisualDrawableFn GetNeighborDrawableFn() const
  {
    return NeighborDrawableFn_;
  }
  void *GetNeighborDrawableCtx() const { return NeighborDrawableCtx_; }

private:
  struct Entry
  {
    uint64_t worldEpoch{0};
    uint64_t sourceRevision{0};
    DependencyStamp deps{};
    ChunkMeshSnapshot data;
    std::unique_ptr<UPipelineCreditGuard> credit;
    uint64_t last_access_sequence{0};
  };
  using Entries = std::unordered_map<glm::ivec3, Entry, IVec3Hash>;
  Entries::iterator FindLeastRecentlyUsed(bool require_credit);
  uint64_t WorldEpoch_{1};
  MeshLightInputs LightInputsPolicy_{MeshLightInputs::Baked};
  uint64_t CapturePolicyGeneration_{1};
  uint64_t NextAccessSequence_{1};
  uint64_t StaleEntryEvictions_{0};
  uint64_t CapacityEvictions_{0};
  uint64_t PressureEvictions_{0};
  Entries Store_;
  ChunkMeshSnapshot::NeighborVisualDrawableFn NeighborDrawableFn_{nullptr};
  void *NeighborDrawableCtx_{nullptr};
  int LastStoreHitN_{0};
  int LastStoreMissN_{0};
};

} // namespace cutum
