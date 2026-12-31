#pragma once
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/MeshGpuPacketBudget.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/GreedyMesher.h"
#include "Diagnostics/MemoryAccounting/CatalogOwnerComposition.h"
#include <unordered_set>

namespace cutum
{
// Stable publication-thread boundary only. Borrow installed cells directly,
// including invalid leases. Queue maxima come from admission, never peaks.
// Rebuild this projection after any publication or backend ownership change.
struct CatalogMeshSources
{
  using Reservations=UPipelineAdmission::ReservationSnapshot;
  static constexpr size_t PacketMinimum=MeshGpuPacketBudget::Minimum(sizeof(UChunkMeshCache::PendingGpuApply));
  static constexpr size_t Awaiting=UChunkMeshCache::kAwaitingLightMaxCount;
  static constexpr size_t AwaitingBytes=UChunkMeshCache::kAwaitingLightMaxBytes;
  static constexpr size_t Captures=UMeshCaptureStore::kMaxRetainedEntries;
  size_t caches{},geometry{},light{},cache_leases{},backend_leases{},references{};
  size_t awaiting{},awaiting_bytes{},captures{},pending{},memo_inputs{},memo_proofs{};
  size_t proofs{};
  const SectionNoSurfaceProof::OwnerSnapshot proof_owners=SectionNoSurfaceProof::Owners();
  bool valid=true;

  template<class World> void WorldMemo(const World &world)
  {
    if (world.NoSurfaceCache.size()>world.NoSurfaceCacheLimit) valid=false;
    for (const auto &entry:world.NoSurfaceCache)
    {
      // A negative answer still owns the inputs used to compute it.
      Add(memo_inputs,1);
      if (entry.second.proof) Add(memo_proofs,1);
    }
  }

  void Cache(const UChunkMeshCache &cache)
  {
    if (!seen.insert(&cache).second) return;
    if (cache.ActiveMeshDelivery_ || cache.ApplyingAwaitingLight_ ||
        (cache.GpuDelivery_ && cache.GpuDelivery_->applying))
    {valid=false;return;}
    const auto count=cache.GetGeometryAwaitingLightCount();
    const auto bytes=cache.GetGeometryAwaitingLightBytes();
    if (count>Awaiting || bytes>AwaitingBytes || bool(count)!=bool(bytes)) valid=false;
    Add(caches,1);
    Add(awaiting,count);
    Add(awaiting_bytes,bytes);
    for (const auto &item:cache.GeometryAwaitingLight_)
    {
      const auto &result=item.second.result;
      if (result.PendingSnapshot || result.InputCatalog!=result.GeometryInputs.catalog) valid=false;
    }
    const auto check=[&](const auto &packet){
      if (!packet.gpuCredit || !packet.gpuCredit->Held()) valid=false;
      Add(pending,1);
    };
    for (const auto &packet:cache.PendingGpuApplies) check(packet);
    if (cache.HasGpuDeliveryOwner()) check(cache.GpuDelivery_->pending);
    const auto start=snapshots;
    cache.InspectCatalogRoots(*this);
    const auto packets=cache.GetPendingGpuAppliesCount();
    // Exactly one snapshot per pending GPU packet. Other top-level
    // snapshots come from CaptureStore. Delivery tails belong to RQ02.
    if (snapshots-start<packets || snapshots-start-packets>Captures) valid=false;
    else Add(captures,snapshots-start-packets);
  }

  template<class Backend> void BackendRoots(const Backend &owner)
  {
    backend=true;
    owner.InspectCatalogRoots(*this);
    backend=false;
  }

  // The process-wide source is joined once, after visiting all member
  // caches. The remainder includes returned values and detached owners.
  std::optional<size_t> ExtraProofs() const
  {
    if (!proof_owners.Current() || proofs>proof_owners.slots ||
        memo_proofs>proof_owners.slots-proofs) return std::nullopt;
    return proof_owners.slots-proofs-memo_proofs;
  }

  bool Bind(CatalogOwnerSourceDomain &d,const Reservations &r) const
  {
    if (!valid || r.snapshot_bytes>r.snapshot_limit || r.result_bytes>r.result_limit ||
        r.gpu_pending_bytes>r.gpu_pending_limit || pending>r.gpu_pending_bytes/PacketMinimum ||
        caches>SIZE_MAX/Captures || caches>SIZE_MAX/Awaiting ||
        geometry>SIZE_MAX-memo_inputs || !ExtraProofs()) return false;
    auto next=d;
    next.mesh_geometry_cells=geometry+memo_inputs;
    next.mesh_light_cells=light;
    next.binding_leases=cache_leases;
    next.backend_leases=backend_leases;
    next.no_surface_proofs=proof_owners.slots;
    next.awaiting_results=caches*Awaiting;
    // Uncredited direct captures also fit the cache's hard entry cap.
    next.capture_snapshots=caches*Captures;
    next.pending_gpu=caches ? r.gpu_pending_limit/PacketMinimum : 0;
    if (BoundCatalogOwnerSource(next).overflow) return false;
    d=next;
    return true;
  }

  void Geometry(const SectionGeometryRenderInputs &) {Add(geometry,1);}
  void LightSnapshot(const SectionRenderLightSnapshot &) {Add(light,1);}
  void NoSurface(const std::shared_ptr<const SectionNoSurfaceProof> &p)
  {if (p && published.insert(p.get()).second) Add(proofs,1);}
  void Binding(const std::shared_ptr<SectionRenderLightBinding> &p)
  {
    if (!p) return;
    Add(references,1);
    auto [it,inserted]=leases.try_emplace(p.get(),Lease{p,backend});
    auto &lease=it->second;
    if (inserted) Add(backend ? backend_leases : cache_leases,1);
    else if (p.owner_before(lease.owner) || lease.owner.owner_before(p)) valid=false;
    else if (!backend && lease.backend)
    {
      // Charge shared cache/backend leases to the cache regardless of order.
      lease.backend=false;
      --backend_leases;
      Add(cache_leases,1);
    }
  }
  template<class Batch> void DrawBatch(const Batch &batch) {Binding(batch.renderLightBinding);}
  template<class Batch> void CrossBatch(const Batch &batch)
  {for (const auto &range:batch.lightRanges) Binding(range.binding);}
  void MeshResult(const MeshBuildResult &result)
  {
    // Two immutable versions per result are already reserved by R03
    // (awaiting) or RQ02 (returned). Include any separate batch leases.
    for (const auto &batch:result.batches) DrawBatch(batch);
  }
  void BlockCatalog(const std::shared_ptr<const BlockDefinitionCatalog> &) {}
  void MeshSnapshot(const ChunkMeshSnapshot &) {Add(snapshots,1);}
private:
  struct Lease {std::weak_ptr<SectionRenderLightBinding> owner;bool backend;};
  std::unordered_map<const SectionRenderLightBinding *,Lease> leases;
  std::unordered_set<const SectionNoSurfaceProof *> published;
  std::unordered_set<const UChunkMeshCache *> seen;
  size_t snapshots{};
  bool backend{};
  void Add(size_t &n,size_t delta)
  {
    if (delta>SIZE_MAX-n) valid=false;
    else n+=delta;
  }
};
}
