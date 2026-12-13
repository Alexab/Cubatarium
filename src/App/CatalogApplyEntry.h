#pragma once
#include "App/ApplicationActionLifetime.h"
#include "WorldGen/Core/LiveCatalogCharge.h"
#include "WorldGen/Core/CatalogWrapperCharge.h"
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
  std::array<uint64_t,8> revisions{};
  size_t definitions{}, gpuDefinition{}, otherDefinitions{};
  struct Publications
  {
    std::array<uint64_t,4> versions{};
    std::array<uintptr_t,4> identities{};
    size_t library{},cpu{},gpu{};
    bool sharedBase{};
  } publications;
  ExecutingApplicationAction::PackSources actionPacks;
  LiveCatalogCharge live;
  CatalogWrapperCharge wrappers;
  bool separateDefinition{};
  unsigned stage{};

  bool MatchesApply(bool mergeReturned) const
  {
    if ((source != Source::Members && source != Source::Bootstrap) || !builds.Idle()) return false;
    const auto now=WorldGenBuildLifetime::Read();
    const auto threads=CatalogThreadLifetime::Read();
    if (!now.revision || now.revision<=builds.revision ||
        now.revision-builds.revision!=(mergeReturned ? 3 : 1) ||
        !threads.known || threadEpoch!=threads.epoch || !CatalogThreadLifetime::Calling()) return false;
    for (size_t i=0;i<now.active.size();++i)
    {
      const bool apply=i==static_cast<size_t>(WorldGenBuildLifetime::Kind::Apply);
      const bool merge=i==static_cast<size_t>(WorldGenBuildLifetime::Kind::Merge);
      if (now.active[i]!=size_t(apply) ||
          now.started[i]-builds.started[i]!=size_t(apply || (merge && mergeReturned))) return false;
    }
    return true;
  }
  bool SoleApply() const { return MatchesApply(false); }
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
  using Validator=bool (*)(const void *,const CatalogApplyEntry &);
  Reader reader;
  Validator validator;
public:
  CatalogApplyScope(const UCore &owner,const void *roots,Reader read,Validator validate=nullptr)
      :core(&owner),view(roots),reader(read),validator(validate) { Current=this; }
  ~CatalogApplyScope() { Current=previous; }
  CatalogApplyScope(const CatalogApplyScope &)=delete;
  CatalogApplyScope &operator=(const CatalogApplyScope &)=delete;
  static bool ResourcesCurrent(const UCore &owner,const CatalogApplyEntry &entry)
  {
    const auto *scope=Current;
    return scope && !scope->previous && scope->core==&owner && scope->view && scope->validator &&
        (entry.source==CatalogApplyEntry::Source::Bootstrap || entry.source==CatalogApplyEntry::Source::Members) &&
        scope->validator(scope->view,entry);
  }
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
    const auto stage=entry.stage;
    entry={};
    entry.stage=stage;
    entry.source=CatalogApplyEntry::Source::Incomplete;
    return entry;
  }
};
}
