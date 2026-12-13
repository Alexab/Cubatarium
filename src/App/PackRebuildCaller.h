#pragma once
#include "App/CatalogApplyEntry.h"
#include "App/ResourcePackBootstrap.h"
#include "Core/Memory/StlSourceStorage.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "WorldGen/Core/MergeRebuildOperationSource.h"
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
          static_cast<size_t>(phase.phase) != self.completed || !self.Boundary())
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

  // Only the distinct, current publications and caller payload. The operation
  // already includes its registry, input manifests and placeholder cache.
  size_t JoinedUpper(const Terms &before,const CatalogApplyEntry &entry,
                     const MergeRebuildOperationReceipt &op,size_t progressBytes=0) const noexcept
  {
    if (!Complete() || !before.supported || !op.Qualified() || op.input_alias ||
        !op.input_extra || op.input_extra!=op.input_manifests ||
        op.QualifiedManifest()!=(std::max)(terms[0].registry,terms[1].registry) ||
        op.QualifiedManifest()>op.QualifiedPrefix() ||
        entry.profile.supplied_families!=CatalogOwnerProfileBinding::AllFamilies ||
        !entry.actionPacks.Covered(entry.callbacks)) return 0;
    const auto same=[&](const Terms &t) {
      return t.supported && t.total>=t.registry && t.total-t.registry==before.total &&
          t.core==before.core && t.borrowed==before.borrowed && t.alias==before.alias &&
          t.local==before.local && t.world==before.world && t.forwarded==before.forwarded;
    };
    for (size_t i=0;i<terms.size();++i)
      if (!same(terms[i]) || manifestInputs[i]!=op.input_extra) return 0;
    if (!same(Storage())) return 0;
    // Both manifest windows use the complete caller. Remove only addresses
    // already included in the live application action storage at the join.
    const auto distinct=Storage(&entry.actionPacks);
    if (!distinct.supported || distinct.total>before.total ||
        before.total-distinct.total>entry.callbacks) return 0;
    const auto &p=entry.publications;
    NameStorageEnvelope sum{op.Qualified(),true,false};
    const auto live=entry.live.Total();
    if (!live) return 0;
    NameStorageAdd(sum,live);
    const auto wrappers=entry.wrappers.Total(entry.domain.resource_roots);
    if (!wrappers || bool(entry.wrappers.independentBase)==p.sharedBase) return 0;
    NameStorageAdd(sum,wrappers);
    NameStorageAdd(sum,progressBytes);
    for (size_t bytes : {distinct.total,p.library,p.gpu,entry.otherDefinitions,entry.callbacks})
      NameStorageAdd(sum,bytes);
    if (!p.sharedBase) NameStorageAdd(sum,p.cpu);
    return sum.supported && !sum.overflow ? sum.requested : 0;
  }
};
}
