#pragma once
#include "Diagnostics/MemoryAccounting/CatalogOwnerComposition.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "World/Core/World.h"
#include "World/Core/WorldCooperativeOps.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/Lighting/AsyncRelightBuilder.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/BoundaryOwnerDomain.h"
#include "World/Streaming/WorldStreaming.h"
#include <string_view>

namespace cutum
{
// Borrow the stable member graph at the owner-thread admission boundary.
// Refresh on creation, replacement, tuning changes or result transfer.
// The application supplies its complete world range. This projection does
// not establish caller, construction, publication or escaped-owner coverage.
struct CatalogWorkerSources
{
  size_t worlds{}, pools{}, workers{}, work_limit{}, cooperative{}, scheduling{};
  std::array<size_t,8> workersByPool{};
  size_t mesh_capacity{}, relight_capacity{}, mesh_returned{}, relight_returned{};
  // R06. A completed write may leave an unload receipt behind. Its
  // lifetime ends at consumption, replacement or retirement of the world.
  size_t receipt_limit{}, receipts{}, receipt_catalogs{}, signatures{};
  size_t sessions{}, session_catalogs{};
  size_t cooperativePendingBytes{}, cooperativeActiveUpper{};

  template<class Range>
  static std::optional<CatalogWorkerSources> Read(const Range &roots)
  {
    CatalogWorkerSources out;
    const auto admission=UPipelineAdmission::Get().ReadReservations();
    if (admission.work_slots>admission.work_slot_limit) return std::nullopt;
    out.work_limit=admission.work_slot_limit;
    for (size_t i=0;i<roots.size();++i)
    {
      const UWorld *world=roots[i];
      if (!world) return std::nullopt;
      bool alias=false;
      for (size_t j=0;j<i;++j) if (roots[j]==world) { alias=true; break; }
      if (alias) continue;
      // These pools are members or unique-owned by each distinct world.
      Member member{out,*world};
      world->InspectCatalogDomain(member);
      if (!member.valid || member.services!=7 || !Add(out.worlds,1)) return std::nullopt;
    }
    if (out.work_limit!=UPipelineAdmission::Get().ReadReservations().work_slot_limit)
      return std::nullopt;
    return out;
  }

  // A returned delivery remains live when a worker refills the ring.
  // Reserve it separately, preserving two handles per mesh and one per
  // relight. The caller must not include these same tails again in R03.
  std::optional<CatalogOwnerSourceDomain> Domain() const
  {
    CatalogOwnerSourceDomain d;
    d.worlds=worlds;
    if (receipts>receipt_limit || receipt_catalogs>receipts || signatures>worlds ||
        sessions>worlds || session_catalogs>sessions ||
        worlds>SIZE_MAX/UAsyncChunkIO::kMaxOutstandingWrites ||
        receipt_limit!=worlds*UAsyncChunkIO::kMaxOutstandingWrites) return std::nullopt;
    d.save_receipts=receipt_limit;
    d.persistence_owners=worlds;
    d.cooperative_sessions=sessions;
    d.pool_workers=workers;
    d.shared_work_slots=work_limit;
    d.cooperative_workers=cooperative;
    d.cooperative_scheduling_locals=scheduling;
    d.mesh_completed_slots=mesh_capacity;
    d.relight_completed_slots=relight_capacity;
    if (!Add(d.mesh_completed_slots,mesh_returned) ||
        !Add(d.relight_completed_slots,relight_returned)) return std::nullopt;
    d.completed_capacities_positive=true;
    if (BoundCatalogOwnerSource(d).overflow) return std::nullopt;
    return d;
  }

private:
  static bool Add(size_t &n,size_t k)
  {
    if (k>SIZE_MAX-n) return false;
    n+=k;
    return true;
  }
  struct Member
  {
    CatalogWorkerSources &out;
    const UWorld &world;
    bool valid{true};
    unsigned services{};
    std::array<const void*,8> seen{};

    void Note(std::string_view kind,const void *identity,JobThreadPoolSnapshot state,size_t cap)
    {
      static constexpr std::string_view names[]={"stream-generation","mesh","capture",
          "relight","io-load","io-background","io-light-flags","cooperative-generation"};
      static constexpr size_t limits[]={4,8,1,4,4,1,1,4};
      size_t i=0;
      while (i<seen.size() && names[i]!=kind) ++i;
      if (!identity || i==seen.size() || cap!=limits[i] || seen[i] || !state.workers ||
          state.workers>cap || state.active>state.workers ||
          std::find(seen.begin(),seen.end(),identity)!=seen.end()) {valid=false; return;}
      seen[i]=identity;
      valid=valid && Add(out.pools,1) && Add(out.workers,state.workers) &&
          Add(out.workersByPool[i],state.workers);
    }
    void Pool(const char *kind,const UJobThreadPool &pool,size_t cap)
    { Note(kind,&pool,pool.GetSnapshot(),cap); }

    void Streaming(const UWorldStreaming *s)
    {
      if (!s) return;
      services|=1;
      if (const auto *scheduler=s->GetChunkScheduler())
      {
        scheduler->InspectJobPools(*this);
        valid=valid && seen[0] && scheduler->GetGenerationOwnerSourceSnapshot().CountsComplete();
      }
    }
    void MeshService(const UWorldMeshService *s)
    {
      if (!s) return;
      services|=2;
      const auto &cache=s->GetCache();
      cache.InspectJobPools(*this);
      const auto capacity=cache.GetMeshCompletedCapacity();
      // Absent lazy builder and an existing unbounded queue both report 0.
      valid=valid && bool(seen[1])==bool(capacity) && cache.GetMeshCompletedSize()<=capacity &&
          Add(out.mesh_capacity,capacity);
      const auto held=BoundaryOwnerDomain::CancellationOwners(cache);
      valid=valid && Add(out.mesh_returned,held[4]) && Add(out.mesh_returned,held[5]);
    }
    void Relight(const UAsyncRelightBuilder *builder)
    {
      if (!builder) return;
      builder->InspectJobPools(*this);
      const auto capacity=builder->GetCompletedCapacity();
      valid=valid && seen[3] && capacity && builder->GetCompletedSize()<=capacity &&
          Add(out.relight_capacity,capacity);
    }
    void Persistence(const UWorldPersistence *p)
    {
      if (!p) return;
      services|=4;
      const auto source=p->ReadTerrainSaveAdmissionSource(world);
      if (!p->IsTerrainSaveAdmissionSourceBound(world,source) ||
          !Add(out.receipt_limit,source.receipt_limit) || !Add(out.receipts,source.receipts))
      {valid=false;return;}
      p->InspectCatalogDomain(*this);
      // Persistence visits the signature slot first, followed by one
      // catalog per receipt, including finished and failed writes.
      valid=valid && persistenceSlots==source.receipts+1;
    }
    void Io(const UAsyncChunkIO *io)
    {
      if (io) {io->InspectJobPools(*this);valid=valid && seen[4] && seen[6];}
    }
    void Coop(const UWorldCooperativeSession *session)
    {
      if (!session) return;
      // Cancellation stops execution but the catalog stays in Save until
      // the session is reset. Charge the slot even when no pool exists.
      SessionCatalog save;
      session->InspectCatalogDomain(save);
      valid=valid && save.slots==1 && Add(out.sessions,1) && Add(out.session_catalogs,save.held);
      const auto pool=session->GetGenerationPoolDomain();
      if (!pool.identity) return;
      Note("cooperative-generation",pool.identity,{pool.pending,pool.active,pool.workers},4);
      valid=valid && pool.dispatchKnown && pool.pending<=2*pool.workers &&
          Add(out.cooperativePendingBytes,pool.pendingBytes) &&
          Add(out.cooperativeActiveUpper,pool.activeUpper);
      const auto s=session->ReadTerrainWorkerSource(world);
      // AdvanceParallelGeneration schedules one local request at a time.
      // BoundCatalogOwnerSource includes 2W in flight and W returning jobs.
      valid=valid && s.Complete() && s.pool_initialized && s.workers==pool.workers &&
          s.inflight<=2*pool.workers && Add(out.cooperative,pool.workers) && Add(out.scheduling,1);
    }
    template<class T> void RelightResult(const T &) {valid=valid && Add(out.relight_returned,1);}
    // The following resources belong to the separate G and R rows.
    template<class T> void BlockStorage(const T &,const char *) {}
    template<class T> void Merge(const T &) {}
    template<class T> void TextureCubes(const T &) {}
    template<class T> void Registry(const T &) {}
    template<class T> void FeaturesValue(const T &) {}
    size_t persistenceSlots{};
    void BlockCatalog(const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
    {
      auto &held=persistenceSlots ? out.receipt_catalogs : out.signatures;
      valid=valid && Add(persistenceSlots,1) && Add(held,size_t(bool(catalog)));
    }
    struct SessionCatalog
    {
      size_t slots{},held{};
      void BlockCatalog(const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
      {++slots;held+=bool(catalog);}
      void CallerText(const std::string &) {}
      void PoolSnapshot(const char *,const void *,JobThreadPoolSnapshot,size_t) {}
    };
  };
};
}
