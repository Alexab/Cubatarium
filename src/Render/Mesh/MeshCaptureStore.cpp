#include "Render/Mesh/MeshCaptureStore.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Mesh/Contracts/BoundaryOverlay.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Mesh/Contracts/MeshNeighborPolicy.h"

namespace cutum
{

namespace
{
bool CompletedLightRequiresRecapture(const UBlockWorld &world,
                                     const ChunkMeshSnapshot &snapshot)
{
  // Calculation completion can establish proof without changing field bytes.
  // Raw input stamps cannot detect this transition. Recapture through normal
  // admission instead of attaching a new proof to an older immutable capture.
  // Stock PhysicalField captures carry neither baked flag and obtain current
  // field authority independently at apply; keep that policy boundary explicit.
  return snapshot.lightInputs == MeshLightInputs::Baked && !snapshot.renderLight &&
         (snapshot.provisionalLightPreview || snapshot.certifiedPaddedLight) &&
         world.CaptureRenderLightSnapshot(snapshot.coord).has_value();
}
} // namespace

UMeshCaptureStore::StorageSnapshot UMeshCaptureStore::InspectStorage() const
{
  StlSourceStorage storage;
  storage.Hash(Store_);
  size_t credits = 0;
  for (const auto &[coord, entry] : Store_)
  {
    if (entry.credit)
    {
      storage.Add(sizeof(UPipelineCreditGuard));
      credits += entry.credit->Held();
    }
  }
  return {storage.bytes, Store_.size(), credits};
}

void UMeshCaptureStore::Invalidate(glm::ivec3 coord) { Store_.erase(coord); }

void UMeshCaptureStore::InvalidateAll() { Store_.clear(); }

bool UMeshCaptureStore::SetLightInputsPolicy(MeshLightInputs policy)
{
  if (LightInputsPolicy_ == policy)
    return false;
  LightInputsPolicy_ = policy;
  if (++CapturePolicyGeneration_ == 0)
    CapturePolicyGeneration_ = 1;
  Store_.clear();
  return true;
}

void UMeshCaptureStore::BumpWorldEpoch()
{
  ++WorldEpoch_;
  if (WorldEpoch_ == 0)
  {
    WorldEpoch_ = 1;
  }
  Store_.clear();
}

std::optional<ChunkMeshSnapshot>
UMeshCaptureStore::TryGet(const UBlockWorld &world, glm::ivec3 coord,
                          uint64_t source_revision)
{
  auto it = Store_.find(coord);
  if (it == Store_.end())
  {
    return std::nullopt;
  }
  if (it->second.worldEpoch != WorldEpoch_ ||
      it->second.data.lightInputs != LightInputsPolicy_ ||
      it->second.data.sourceCaptureGeneration != CapturePolicyGeneration_)
  {
    Store_.erase(it);
    ++StaleEntryEvictions_;
    return std::nullopt;
  }
  if (it->second.sourceRevision != source_revision)
  {
    Store_.erase(it);
    ++StaleEntryEvictions_;
    return std::nullopt;
  }
  if (!it->second.data.InputsStillValid(world, NeighborDrawableFn_,
                                        NeighborDrawableCtx_) ||
      CompletedLightRequiresRecapture(world, it->second.data))
  {
    Store_.erase(it);
    ++StaleEntryEvictions_;
    return std::nullopt;
  }
  it->second.last_access_sequence = NextAccessSequence_++;
  return it->second.data;
}

bool UMeshCaptureStore::TryAcquireSnapshotCredit()
{
  auto &admission = UPipelineAdmission::Get();
  if (admission.TryAcquireSnapshotBytes(kEstimatedChunkSnapshotBytes))
  {
    return true;
  }
  const auto oldest = FindLeastRecentlyUsed(/*require_credit=*/true);
  if (oldest == Store_.end())
  {
    return false;
  }
  Store_.erase(oldest);
  ++PressureEvictions_;
  return admission.TryAcquireSnapshotBytes(kEstimatedChunkSnapshotBytes);
}

UMeshCaptureStore::Entries::iterator
UMeshCaptureStore::FindLeastRecentlyUsed(const bool require_credit)
{
  auto oldest = Store_.end();
  for (auto it = Store_.begin(); it != Store_.end(); ++it)
  {
    if (require_credit && (!it->second.credit || !it->second.credit->Held()))
    {
      continue;
    }
    if (oldest == Store_.end() ||
        it->second.last_access_sequence < oldest->second.last_access_sequence)
    {
      oldest = it;
    }
  }
  return oldest;
}

bool UMeshCaptureStore::TryCommit(glm::ivec3 coord, uint64_t source_revision,
                                  uint64_t world_epoch,
                                  ChunkMeshSnapshot snapshot,
                                  const DependencyStamp *captured_deps,
                                  std::unique_ptr<UPipelineCreditGuard> credit)
{
  return TryCommitRetaining(coord, source_revision, world_epoch, snapshot,
                            captured_deps, credit);
}

bool UMeshCaptureStore::TryCommitRetaining(
    glm::ivec3 coord, uint64_t source_revision, uint64_t world_epoch,
    ChunkMeshSnapshot &snapshot, const DependencyStamp *captured_deps,
    std::unique_ptr<UPipelineCreditGuard> &credit)
{
  if (world_epoch == 0 || world_epoch != WorldEpoch_ ||
      ((snapshot.sourceWorldEpoch == 0) !=
       (snapshot.sourceCaptureGeneration == 0)) ||
      (snapshot.sourceWorldEpoch != 0 &&
       snapshot.sourceWorldEpoch != world_epoch) ||
      snapshot.lightInputs != LightInputsPolicy_ ||
      (snapshot.sourceCaptureGeneration != CapturePolicyGeneration_ &&
       !(snapshot.sourceWorldEpoch == 0 &&
         snapshot.sourceCaptureGeneration == 0)) ||
      (captured_deps != nullptr &&
       (captured_deps->mesh_light_inputs != LightInputsPolicy_ ||
        captured_deps->capture_policy_generation != CapturePolicyGeneration_)))
  {
    return false;
  }
  auto found = Store_.find(coord);
  if (found == Store_.end())
  {
    if (Store_.size() < kMaxRetainedEntries)
      found = Store_.try_emplace(coord).first;
    else
    {
      // A replacement reuses the oldest node at the same bucket load.
      auto node = Store_.extract(FindLeastRecentlyUsed(/*require_credit=*/false));
      node.key() = coord;
      found = Store_.insert(std::move(node)).position;
      ++CapacityEvictions_;
    }
  }
  static_assert(std::is_nothrow_move_assignable_v<ChunkMeshSnapshot>);
  static_assert(std::is_nothrow_copy_assignable_v<DependencyStamp>);
  Entry &entry = found->second;
  snapshot.sourceWorldEpoch = world_epoch;
  snapshot.sourceCaptureGeneration = CapturePolicyGeneration_;
  entry.worldEpoch = world_epoch;
  entry.sourceRevision = source_revision;
  entry.deps = captured_deps ? *captured_deps : DependencyStamp{};
  entry.data = std::move(snapshot);
  entry.credit = std::move(credit);
  entry.last_access_sequence = NextAccessSequence_++;
  return true;
}

void UMeshCaptureStore::Commit(glm::ivec3 coord, uint64_t source_revision,
                               uint64_t world_epoch, ChunkMeshSnapshot snapshot,
                               std::unique_ptr<UPipelineCreditGuard> credit)
{
  (void)TryCommit(coord, source_revision, world_epoch, std::move(snapshot),
                  nullptr, std::move(credit));
}

std::optional<ChunkMeshSnapshot>
UMeshCaptureStore::CaptureAndStore(const UBlockWorld &world, glm::ivec3 coord,
                                   uint64_t source_revision)
try
{
  // Q7/R2: reserve snapshot credit before Capture; fail ⇒ nullopt (not empty).
  // Audit R12: credit lives with Store_ entry until Invalidate/BumpWorldEpoch.
  if (!TryAcquireSnapshotCredit())
  {
    return std::nullopt;
  }
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot,
                              kEstimatedChunkSnapshotBytes, true);
  const uint64_t capture_epoch = WorldEpoch_;
  const uint64_t capture_generation = CapturePolicyGeneration_;
  ChunkMeshSnapshot snap = ChunkMeshSnapshot::Capture(
      world, coord, source_revision, NeighborDrawableFn_, NeighborDrawableCtx_,
      LightInputsPolicy_);
  snap.sourceWorldEpoch = capture_epoch;
  snap.sourceCaptureGeneration = capture_generation;
  auto owned = std::make_unique<UPipelineCreditGuard>(std::move(credit));
  if (!TryCommit(coord, source_revision, capture_epoch, std::move(snap),
                 nullptr, std::move(owned)))
    return std::nullopt;
  return Store_.at(coord).data;
}
catch (const std::bad_alloc &)
{
  return std::nullopt;
}

std::optional<ChunkMeshSnapshot>
UMeshCaptureStore::TakeOrRefresh(const UBlockWorld &world, glm::ivec3 coord,
                                 uint64_t source_revision, int &refresh_budget)
{
  if (auto hit = TryGet(world, coord, source_revision))
  {
    ++LastStoreHitN_;
    return hit;
  }
  ++LastStoreMissN_;
  if (refresh_budget <= 0)
  {
    return std::nullopt;
  }
  --refresh_budget;
  return CaptureAndStore(world, coord, source_revision);
}

std::optional<ChunkMeshSnapshot> UMeshCaptureStore::RefreshIncrementalShell(
    const UBlockWorld &world, glm::ivec3 coord, uint64_t source_revision,
    uint8_t face_mask)
{
  auto it = Store_.find(coord);
  if (it != Store_.end() &&
      (it->second.sourceRevision != source_revision ||
       it->second.worldEpoch != WorldEpoch_ ||
       it->second.data.lightInputs != LightInputsPolicy_ ||
       it->second.data.sourceCaptureGeneration != CapturePolicyGeneration_ ||
       !it->second.data.InputsStillValid(world, NeighborDrawableFn_,
                                         NeighborDrawableCtx_) ||
       CompletedLightRequiresRecapture(world, it->second.data)))
  {
    Store_.erase(it);
    ++StaleEntryEvictions_;
    it = Store_.end();
  }
  if (it == Store_.end() || face_mask == 0)
  {
    int budget = 1;
    return TakeOrRefresh(world, coord, source_revision, budget);
  }
  it->second.last_access_sequence = NextAccessSequence_++;
  // Physical captures already validate all seven whole-content stamps and
  // absence evidence. A changed face required the full capture above; an
  // unchanged one must not acquire drawable state or legacy light counters.
  if (LightInputsPolicy_ == MeshLightInputs::PhysicalField)
  {
    ++LastStoreHitN_;
    return it->second.data;
  }
  ChunkMeshSnapshot snap = it->second.data;
  const glm::ivec3 origin = snap.ChunkOrigin();
  uint8_t missing_faces = snap.boundaryOverlay.missingNeighborFaces;
  for (int face = 0; face < 6; ++face)
  {
    if ((face_mask & (1u << face)) == 0)
    {
      continue;
    }
    const int axis = face / 2;
    const int sign = (face % 2 == 0) ? -1 : 1;
    glm::ivec3 neighbor_coord = coord;
    neighbor_coord[axis] += sign;
    const UChunk *neighbor_chunk =
        world.GetChunkManager().GetChunk(neighbor_coord);
    const bool neighbor_loaded = neighbor_chunk != nullptr;
    const bool known_world_exterior =
        !neighbor_loaded && ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                                world, neighbor_coord, axis, sign);
    bool neighbor_visually_drawable = neighbor_loaded;
    if (neighbor_loaded && NeighborDrawableFn_)
    {
      neighbor_visually_drawable =
          NeighborDrawableFn_(NeighborDrawableCtx_, neighbor_coord);
    }
    // Geom stamp only; drawable affects overlay mask, not stamp equality.
    snap.inputStamps[static_cast<size_t>(face + 1)] =
        ChunkInputStamp::Capture(neighbor_coord, neighbor_chunk,
                                 /*reads_light=*/false,
                                 /*reads_content=*/true);
    for (int u = 0; u < CHUNK_SIZE; ++u)
    {
      for (int v = 0; v < CHUNK_SIZE; ++v)
      {
        glm::ivec3 local(0);
        const int u_axis = (axis + 1) % 3;
        const int v_axis = (axis + 2) % 3;
        local[axis] = sign < 0 ? -1 : CHUNK_SIZE;
        local[u_axis] = u;
        local[v_axis] = v;
        const glm::ivec3 worldPos = origin + local;
        const int cell = u + v * CHUNK_SIZE;
        const int flat = face * ChunkMeshSnapshot::kShellFaceCells + cell;
        BlockId raw = BLOCK_AIR;
        if (neighbor_chunk)
        {
          raw = neighbor_chunk->GetBlockLocal(
              UChunkManager::WorldToLocal(worldPos));
        }
        else
        {
          raw = world.GetBlock(worldPos);
        }
        snap.shellBlocks[static_cast<size_t>(flat)] = raw;
        snap.shellNeighborState[static_cast<size_t>(flat)] =
            static_cast<uint8_t>(
                known_world_exterior
                    ? NeighborLoadState::Air
                    : ClassifyShellCell(neighbor_loaded, raw,
                                        neighbor_visually_drawable));
        snap.shellFluid[static_cast<size_t>(flat)] =
            PackFluidCellState(world.GetFluidState(worldPos));
      }
    }
    // Same contract as full Capture: Missing only for true unload. SoftDefer /
    // !drawable stays in ClassifyShellCell (Unlit), not overlay Missing.
    if (!neighbor_loaded && !known_world_exterior)
      missing_faces = static_cast<uint8_t>(missing_faces | (1u << face));
    else
      missing_faces = static_cast<uint8_t>(missing_faces & ~(1u << face));
  }
  BoundaryOverlaySetMissingFaces(snap.boundaryOverlay, missing_faces);
  // A21-09: preserve snapshot credit across IncrementalShell Commit replace.
  std::unique_ptr<UPipelineCreditGuard> credit;
  auto store_it = Store_.find(coord);
  if (store_it != Store_.end() && store_it->second.credit)
  {
    credit = std::move(store_it->second.credit);
  }
  if (!TryCommit(coord, source_revision, snap.sourceWorldEpoch, snap, nullptr,
                 std::move(credit)))
    return std::nullopt;
  ++LastStoreHitN_;
  return snap;
}

} // namespace cutum
