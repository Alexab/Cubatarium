#pragma once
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

  struct Terms
  {
    size_t core{}, borrowed{}, local{}, registry{}, total{};
    bool alias{}, supported{};
  };
  Terms Read(const MergeManifestAdmission &phase) const noexcept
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
    if (!out.alias) selection(argument);
    out.borrowed = storage.bytes.requested - out.core;
    selection(normalized);
    storage.Text(key);
    out.local = storage.bytes.requested - out.core - out.borrowed;
    out.registry = phase.compound;
    storage.Add(phase.compound);
    out.supported = storage.bytes.supported && !storage.bytes.overflow &&
        phase.supported && !phase.overflow && phase.compound && !phase.input_alias &&
        phase.input_extra == phase.input_manifests && phase.input_extra &&
        phase.compound >= phase.input_extra && &normalized != &argument &&
        &normalized != &active && &normalized != &pending;
    if (out.supported) out.total = storage.bytes.requested;
    return out;
  }

  std::array<Terms, 2> terms{};
  size_t completed{};
  bool running{}, failed{};

  MergeManifestObserver Observer() noexcept
  {
    return {this, [](void *context, const MergeManifestAdmission &phase) noexcept {
      auto &self = *static_cast<PackRebuildCaller *>(context);
      if (self.failed || self.running || self.completed >= self.terms.size() ||
          static_cast<size_t>(phase.phase) != self.completed)
      {
        self.failed = true;
        return;
      }
      auto &row = self.terms[self.completed];
      row = self.Read(phase);
      self.failed = !row.supported;
      self.running = true;
    }, [](void *context, const MergeManifestAdmission &phase, bool committed) noexcept {
      auto &self = *static_cast<PackRebuildCaller *>(context);
      if (self.failed || !self.running || !committed ||
          static_cast<size_t>(phase.phase) != self.completed ||
          phase.compound != self.terms[self.completed].registry)
      {
        self.failed = true;
        return;
      }
      self.running = false;
      ++self.completed;
    }};
  }
  bool Complete() const noexcept { return !failed && !running && completed == terms.size(); }
};
}
