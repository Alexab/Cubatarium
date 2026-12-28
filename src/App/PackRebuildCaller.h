#pragma once
#include "App/CatalogApplyEntry.h"
#include "App/PackMergeTransition.h"
#include "App/ResourcePackBootstrap.h"
#include "Core/Memory/StlSourceStorage.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "Diagnostics/MemoryAccounting/MergeRebuildOperationSource.h"
#include <array>

namespace cutum
{
// Borrowed only for the synchronous Rebuild call. No retained peak, no
// manifest copy here (the registry already charges its input_extra).
struct PackRebuildCaller
{
  const ResourcePacksConfig &config;
  const std::vector<std::string> &enabled, &pendingIds;
  const ResourcePackSelection &active, &pending, &argument, &normalized;
  const std::string &lastKey, &fingerprint, &key;
  ForwardedPackInputs outer{};
  struct WorldPacks
  {
    const std::vector<std::string> &enabled, &primary, &secondary;
    const std::string &owner, &fingerprint;
  };
  const WorldPacks *world{};

  struct Terms
  {
    size_t core{}, borrowed{}, local{}, registry{}, total{}, world{}, forwarded{};
    bool alias{}, supported{};
    bool operator==(const Terms &t) const noexcept
    {
      return core==t.core && borrowed==t.borrowed && local==t.local && registry==t.registry &&
          total==t.total && world==t.world && forwarded==t.forwarded && alias==t.alias &&
          supported==t.supported;
    }
  };
  Terms Storage(const ExecutingApplicationAction::PackSources *charged=nullptr) const noexcept
  {
    StlSourceStorage storage;
    const auto ids = [&](const auto &values) {
      storage.VectorBacking(values);
      for (const auto &id : values) storage.Text(id);
    };
    const auto selection = [&](const ResourcePackSelection &value) {
      ids(value.Primary);
      ids(value.Secondary);
      storage.Text(value.WorldgenOwner);
    };
    Terms out;
    ids(config.DefaultPrimary);
    ids(config.DefaultSecondary);
    ids(config.DefaultEnabled);
    storage.Text(config.PlaceholderBackground);
    ids(enabled);
    ids(pendingIds);
    selection(active);
    selection(pending);
    storage.Text(lastKey);
    storage.Text(fingerprint);
    out.core = storage.bytes.requested;
    // Only the argument can refer to an existing core selection. A distinct
    // argument may belong to a wider caller and remains a separate term.
    out.alias = &argument == &active || &argument == &pending;
    if (!out.alias && !(charged && charged->Selection(&argument))) selection(argument);
    out.borrowed = storage.bytes.requested - out.core;
    selection(normalized);
    storage.Text(key);
    out.local = storage.bytes.requested - out.core - out.borrowed;
    if (world)
    {
      ids(world->enabled);
      ids(world->primary);
      ids(world->secondary);
      storage.Text(world->owner);
      storage.Text(world->fingerprint);
    }
    out.world = storage.bytes.requested - out.core - out.borrowed - out.local;
    const size_t before = storage.bytes.requested;
    if (outer.selection && outer.selection != &active && outer.selection != &pending &&
        outer.selection != &argument && outer.selection != &normalized &&
        !(charged && charged->Selection(outer.selection)))
      selection(*outer.selection);
    if (outer.ids)
    {
      const auto member = [&](const ResourcePackSelection &s) {
        return outer.ids == &s.Primary || outer.ids == &s.Secondary;
      };
      if (outer.ids != &enabled && outer.ids != &pendingIds && outer.ids != &config.DefaultPrimary &&
          outer.ids != &config.DefaultSecondary && outer.ids != &config.DefaultEnabled &&
          !member(active) && !member(pending) && !member(argument) && !member(normalized) &&
          !(charged && charged->Ids(outer.ids)) &&
          !(world && (outer.ids == &world->primary || outer.ids == &world->secondary ||
                      outer.ids == &world->enabled))) ids(*outer.ids);
    }
    // The text is either a CLI owner or a local copy of the pre-load fingerprint.
    if (outer.text && outer.text!=&active.WorldgenOwner && outer.text!=&pending.WorldgenOwner &&
        outer.text!=&argument.WorldgenOwner && outer.text!=&normalized.WorldgenOwner &&
        !(charged && charged->Text(outer.text)) &&
        !(world && (outer.text == &world->owner || outer.text == &world->fingerprint)))
      storage.Text(*outer.text);
    out.forwarded = storage.bytes.requested - before;
    out.supported = !(outer.selection && (outer.ids || outer.text)) &&
        storage.bytes.supported && !storage.bytes.overflow &&
        &normalized != &argument &&
        &normalized != &active && &normalized != &pending;
    if (out.supported) out.total = storage.bytes.requested;
    return out;
  }

  Terms Read(const MergeManifestAdmission &phase) const noexcept
  {
    auto out=Storage();
    out.registry=phase.compound;
    out.supported=out.supported && phase.supported && !phase.overflow && !phase.input_alias &&
        phase.input_extra && phase.input_extra==phase.input_manifests &&
        phase.compound>=phase.input_extra && phase.compound<=SIZE_MAX-out.total;
    out.total=out.supported ? out.total+phase.compound : 0;
    return out;
  }

  std::array<Terms, 2> terms{};
  std::array<size_t,2> manifestInputs{};
  size_t completed{};
  bool running{}, failed{};

  const CatalogApplyEntry *construction{};
  const PackMergeTransition *transition{};
  unsigned boundaries{};
  // Called under the merge lock. Read only lifetime counters here.
  bool Boundary() noexcept
  {
    if (!construction) return true;
    if (!construction->MatchesConstruction(true,false)) return false;
    ++boundaries;
    return true;
  }
  MergeManifestObserver Observer(const CatalogApplyEntry *entry=nullptr) noexcept
  {
    construction=entry;
    return {this, [](void *context, const MergeManifestAdmission &phase) noexcept {
      auto &self = *static_cast<PackRebuildCaller *>(context);
      if (self.failed || self.running || self.completed >= self.terms.size() ||
          static_cast<size_t>(phase.phase) != self.completed || !self.Boundary() ||
          (self.transition && !self.transition->Matches(phase)))
      {
        self.failed = true;
        return;
      }
      auto &row = self.terms[self.completed];
      self.manifestInputs[self.completed]=phase.input_extra;
      row = self.Read(phase);
      self.failed = !row.supported;
      self.running = true;
    }, [](void *context, const MergeManifestAdmission &phase, bool committed) noexcept {
      auto &self = *static_cast<PackRebuildCaller *>(context);
      if (self.failed || !self.running || !committed ||
          static_cast<size_t>(phase.phase) != self.completed ||
          phase.compound != self.terms[self.completed].registry || !self.Boundary())
      {
        self.failed = true;
        return;
      }
      self.running = false;
      ++self.completed;
    }};
  }
  bool Complete() const noexcept { return !failed && !running && completed == terms.size(); }

  // Freeze the caller contribution before Rebuild can change the registry.
  // The operation owns both manifest copies, the registry and placeholder.
  struct CallerProfile
  {
    Terms before,distinct;
    std::array<uint64_t,8> revisions{};
    std::array<uint64_t,4> versions{};
    std::array<uintptr_t,4> identities{};
    ExecutingApplicationAction::PackSources actions;
    size_t live{},wrappers{},progress{},library{},gpu{},independentCpu{},definitions{},callbacks{},upper{};
    bool shared{};
    bool operator==(const CallerProfile &p) const noexcept
    {
      return before==p.before && distinct==p.distinct && revisions==p.revisions &&
          versions==p.versions && identities==p.identities && actions==p.actions &&
          live==p.live && wrappers==p.wrappers && progress==p.progress && library==p.library &&
          gpu==p.gpu && independentCpu==p.independentCpu && definitions==p.definitions &&
          callbacks==p.callbacks && upper==p.upper && shared==p.shared;
    }
  };
  CallerProfile Prepare(const CatalogApplyEntry &entry,size_t progressBytes=0) const noexcept
  {
    CallerProfile out;
    if (entry.profile.supplied_families!=CatalogOwnerProfileBinding::AllFamilies ||
        !entry.actionPacks.Covered(entry.callbacks)) return {};
    out.before=Storage();
    out.actions=entry.actionPacks;
    out.distinct=Storage(&out.actions);
    const auto &p=entry.publications;
    out.live=entry.live.Total();
    out.wrappers=entry.wrappers.Total(entry.domain.resource_roots);
    if (!out.before.supported || !out.distinct.supported || out.distinct.total>out.before.total ||
        out.before.total-out.distinct.total>entry.callbacks || !out.live || !out.wrappers ||
        bool(entry.wrappers.independentBase)==p.sharedBase) return {};
    out.revisions=entry.revisions;
    out.versions=p.versions;
    out.identities=p.identities;
    out.shared=p.sharedBase;
    out.progress=progressBytes;
    out.library=p.library;
    out.gpu=p.gpu;
    out.independentCpu=p.sharedBase ? 0 : p.cpu;
    out.definitions=entry.otherDefinitions;
    out.callbacks=entry.callbacks;
    NameStorageEnvelope sum{out.distinct.total,true,false};
    for (auto bytes:{out.live,out.wrappers,out.progress,out.library,out.gpu,
                    out.independentCpu,out.definitions,out.callbacks})
      NameStorageAdd(sum,bytes);
    if (sum.supported && !sum.overflow) out.upper=sum.requested;
    return out;
  }

  size_t JoinedUpper(const CallerProfile &profile,const CatalogApplyEntry &entry,
                     const MergeRebuildOperationReceipt &op,size_t progressBytes=0) const noexcept
  {
    if (!profile.upper || !Complete() || !op.Qualified() || op.input_alias ||
        !op.input_extra || op.input_extra!=op.input_manifests ||
        op.QualifiedManifest()!=(std::max)(terms[0].registry,terms[1].registry) ||
        op.QualifiedManifest()>op.QualifiedPrefix() || !(profile==Prepare(entry,progressBytes)) ||
        op.Qualified()>SIZE_MAX-profile.upper) return 0;
    const auto &before=profile.before;
    const auto same=[&](const Terms &t) {
      return t.supported && t.total>=t.registry && t.total-t.registry==before.total &&
          t.core==before.core && t.borrowed==before.borrowed && t.alias==before.alias &&
          t.local==before.local && t.world==before.world && t.forwarded==before.forwarded;
    };
    for (size_t i=0;i<terms.size();++i)
      if (!same(terms[i]) || manifestInputs[i]!=op.input_extra) return 0;
    return profile.upper+op.Qualified();
  }
};
}
