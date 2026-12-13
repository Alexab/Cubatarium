#pragma once
#include "WorldGen/Core/CatalogOwnerProfileBinding.h"
#include "WorldGen/Core/WorldGenBuildLifetime.h"
#include "Core/Jobs/CatalogThreadLifetime.h"

namespace cutum
{
class UCore;

// Current terms only. No owning handles survive the launcher traversal.
// The first Apply runs during LoadConfig, before GUI and catalog publication.
struct CatalogApplyEntry
{
  enum class Source { Missing, Bootstrap, Incomplete, Members };
  Source source{Source::Missing};
  WorldGenBuildLifetime::State builds;
  uint64_t threadEpoch{};
  CatalogOwnerProfileBinding profile;
  CatalogOwnerSourceDomain domain;
  std::array<size_t,static_cast<size_t>(CatalogOwnerRow::Count)> slots{};
  size_t total{}, callbacks{};

  bool SoleApply() const
  {
    if (source != Source::Members || !builds.Idle()) return false;
    const auto now=WorldGenBuildLifetime::Read();
    const auto threads=CatalogThreadLifetime::Read();
    return now.revision && now.revision==builds.revision+1 &&
        now.active[static_cast<size_t>(WorldGenBuildLifetime::Kind::Apply)]==1 &&
        threads.known && threadEpoch==threads.epoch && CatalogThreadLifetime::Calling();
  }
};

// The launcher owns the referenced handles until this scope retires. A
// worker, nested launcher or unrelated core cannot borrow the outer view.
class CatalogApplyScope
{
  inline static thread_local const CatalogApplyScope *Current{};
  const CatalogApplyScope *previous{Current};
  const UCore *core;
  const void *view;
  using Reader=bool (*)(const void *,CatalogApplyEntry &);
  Reader reader;
public:
  CatalogApplyScope(const UCore &owner,const void *roots,Reader read)
      :core(&owner),view(roots),reader(read) { Current=this; }
  ~CatalogApplyScope() { Current=previous; }
  CatalogApplyScope(const CatalogApplyScope &)=delete;
  CatalogApplyScope &operator=(const CatalogApplyScope &)=delete;
  static CatalogApplyEntry Read(const UCore &owner)
  {
    const auto *scope=Current;
    if (!scope || scope->previous || scope->core!=&owner || !scope->view || !scope->reader ||
        !CatalogThreadLifetime::Calling()) return {};
    CatalogApplyEntry entry;
    entry.builds=WorldGenBuildLifetime::Read();
    entry.source=CatalogApplyEntry::Source::Incomplete;
    if (!entry.builds.Idle()) return entry;
    try
    {
      if (scope->reader(scope->view,entry) && entry.builds.Current()) return entry;
    }
    catch (const std::bad_alloc &) { /* Missing observation cannot grant admission. */ }
    entry={};
    entry.source=CatalogApplyEntry::Source::Incomplete;
    return entry;
  }
};
}
