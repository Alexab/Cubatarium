#pragma once
#include "Core/Jobs/CatalogThreadLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogOwnerProfileBinding.h"

namespace cutum
{
// For a stable owner-thread graph. Other registered pool capacity, including
// pools in construction and old pools still joining, is charged exactly once.
// A later admission must refresh after a lifetime change. The caller still
// has to establish the allowed callback and source profiles independently.
struct CatalogThreadSources
{
  CatalogOwnerSourceDomain domain;
  CatalogOwnerSourceEnvelope owners;
  CatalogRuntimeTextSourceCounts text;
  PipelineWeakShellEnvelope shells;
  uint64_t epoch{};

  static std::optional<CatalogThreadSources> Join(CatalogOwnerSourceDomain members,
      CatalogThreadLifetime before,CatalogThreadLifetime after)
  {
    if (!CatalogThreadLifetime::Calling() || !before.known || !after.known ||
        !before.callers || before.epoch!=after.epoch || before.callers!=after.callers ||
        before.workers!=after.workers || members.pool_workers>before.workers)
      return std::nullopt;
    members.calling_threads=before.callers;
    members.constructing_workers=before.workers-members.pool_workers;
    members.thread_domain_known=true;
    const auto owners=BoundCatalogOwnerSource(members);
    const auto text=BoundCatalogRuntimeTextCopies(members);
    // Shell size is conditional on the desktop make_shared factories.
    const auto shells=BoundPipelineWeakShells(owners.thread_upper,true,true);
    if (owners.overflow || text.overflow || shells.overflow || !shells.supported ||
        text.name_threads!=owners.thread_upper) return std::nullopt;
    return CatalogThreadSources{members,owners,text,shells,before.epoch};
  }
};
}
