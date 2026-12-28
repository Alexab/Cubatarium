#pragma once
#include "Diagnostics/MemoryAccounting/CatalogRootSources.h"
#include "WorldGen/Core/WorldGenVersionBounds.h"

namespace cutum
{
// Member terms only. Missing external callbacks or construction providers
// cannot be inferred from an idle worldgen loader or a complete slot sum.
struct CatalogMemberProjection
{
  using Row=CatalogOwnerRow;
  std::array<size_t,static_cast<size_t>(Row::Count)> slots{};
  CatalogThreadSources threads;
  WorldGenVersionBounds versions;
  size_t weakReserve{},total{};
  uint64_t loaderRevision{},candidateRevision{};
  struct Boundary
  {
    WorldGenBuildLifetime::State builds=WorldGenBuildLifetime::Read();
    CatalogThreadLifetime threads=CatalogThreadLifetime::Read();
  };

  static std::optional<CatalogMemberProjection> Read(const CatalogRootSources &roots,
                                                     const Boundary &start)
  {
    if (!start.builds.Current() || roots.activeSlots!=3 || !roots.Worlds() ||
        !roots.Resources() || !roots.catalogs) return std::nullopt;
    const auto joined=roots.Threads();
    if (!joined || !start.threads.known || start.threads.epoch!=joined->epoch)
      return std::nullopt;
    const auto &aliases=roots.EscapedRegistries();
    const auto live=WorldGenVersionBounds::Read(aliases.data(),aliases.size());
    const auto reserve=WorldGenVersionBounds::WeakReserve(true);
    if (!live || !reserve.supported || reserve.overflow) return std::nullopt;
    CatalogMemberProjection out;
    out.threads=*joined;
    // Detached owners have an exact factory + payload term in the binding.
    // Only aliases retaining a registry within a live pack need a slot.
    if (joined->domain.escaped_root_slots!=aliases.size()) return std::nullopt;
    out.threads.domain.escaped_root_slots=live->parentAliases;
    out.threads.owners=BoundCatalogOwnerSource(out.threads.domain);
    out.threads.text=BoundCatalogRuntimeTextCopies(out.threads.domain);
    if (out.threads.text.overflow) return std::nullopt;
    out.versions=*live;
    out.weakReserve=reserve.requested;
    out.loaderRevision=start.builds.revision;
    out.candidateRevision=start.builds.candidateRevision;
    const auto &d=out.threads.domain;
    const auto &o=out.threads.owners;
    if (!d.completed_capacities_positive || !d.thread_domain_known || o.overflow ||
        d.escaped_root_slots+live->detachedAliases!=roots.Escaped()) return std::nullopt;

    // All nonnegative subexpressions below are covered by the checked
    // BoundCatalogOwnerSource calculation in CatalogThreadSources::Join.
    const auto put=[&](Row id,size_t value){out.slots[static_cast<size_t>(id)]=value;};
    put(Row::G01,roots.activeSlots);
    put(Row::G02,d.resource_roots);
    put(Row::G03,2*d.worlds);
    put(Row::G04,d.escaped_root_slots);
    put(Row::T01,o.shared_work_catalog_slots);
    put(Row::T02,o.thread_reader_slots+o.pin_slots);
    // T03 weak/text and T04 thread capacity are factors, not more roots.
    put(Row::T03,0);
    put(Row::T04,0);
    put(Row::RQ01,o.cooperative_content_slots);
    put(Row::RQ02,2*d.mesh_completed_slots);
    put(Row::RQ03,d.relight_completed_slots);
    put(Row::R01,2*d.installed_fields+d.world_memos);
    put(Row::R02,d.mesh_geometry_cells+d.mesh_light_cells+2*d.binding_leases);
    put(Row::R03,d.capture_snapshots+2*(d.awaiting_results+d.pending_gpu));
    put(Row::R04,2*d.backend_leases);
    put(Row::R05,d.no_surface_proofs);
    put(Row::R06,o.save_catalog_slots);
    // G04 contains the known escaped aliases. Detached diagnostic bytes
    // are separate. A zero here cannot qualify other constructor paths.
    put(Row::P01,d.construction_root_slots);
    for (auto n:out.slots)
    {
      if (n>SIZE_MAX-out.total) return std::nullopt;
      out.total+=n;
    }
    const auto end=CatalogThreadLifetime::Read();
    if (out.total!=o.catalog_root_slots || !end.known || end.epoch!=joined->epoch ||
        !roots.Mesh().proof_owners.Current() || !start.builds.Current()) return std::nullopt;
    return out;
  }
};
}
