#ifndef BLOCKDEFINITIONSTORAGE_H
#define BLOCKDEFINITIONSTORAGE_H

#include "Blocks/BlockDefinition.h"
#include "Blocks/DefinitionPublicationStorage.h"
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace cutum
{

struct BlockDefinitionCatalog
{
private:
  // Destroyed last so the charge covers destruction of both maps.
  DefinitionPublicationStorage Publication;
public:
  BlockDefinitionCatalog() = default;
  BlockDefinitionCatalog(const BlockDefinitionCatalog &other)
      : ById(other.ById), NameToId(other.NameToId)
  {
  }
  BlockDefinitionCatalog &operator=(const BlockDefinitionCatalog &other)
  {
    if (this != &other)
    {
      BlockDefinitionCatalog next(other);
      ById.swap(next.ById);
      NameToId.swap(next.NameToId);
      GeometryLineage = next.GeometryLineage;
      Publication.Reset();
    }
    return *this;
  }

  std::unordered_map<BlockId, BlockDefinition> ById;
  std::unordered_map<std::string, BlockId> NameToId;

  uint64_t GeometryRevision() const noexcept { return GeometryLineage; }

  /// Qualified preallocation upper for this immutable publication. Zero means
  /// the producing path has no source declaration. Detached copies start at zero.
  std::size_t RetainedPublicationSourceUpper() const noexcept
  {
    return Publication.Upper();
  }

private:
  friend class UBlockDefinitionStorage;
  static uint64_t NextGeometryRevision()
  {
    static std::atomic<uint64_t> issued{0};
    auto previous = issued.load(std::memory_order_relaxed);
    do
    {
      if (previous == (std::numeric_limits<uint64_t>::max)())
        throw std::overflow_error("block geometry catalog identity exhausted");
    } while (!issued.compare_exchange_weak(previous, previous + 1,
                                           std::memory_order_relaxed));
    return previous + 1;
  }
  uint64_t GeometryLineage{NextGeometryRevision()};
};

inline uint64_t GeometryCatalogRevision(
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog) noexcept
{
  return catalog ? catalog->GeometryRevision() : 0;
}

inline bool SameGeometryCatalog(
    const std::shared_ptr<const BlockDefinitionCatalog> &first,
    const std::shared_ptr<const BlockDefinitionCatalog> &second) noexcept
{
  return first && second && first->GeometryRevision() == second->GeometryRevision();
}

enum class BlockEmissionPublicationStatus : uint8_t
{
  Unsupported,
  Conflict,
  Unchanged,
  Published,
};

/// Transient result of a scalar emission edit. Only successful/no-op results
/// carry catalogs. Consumers validate light against the full CurrentCatalog.
struct BlockEmissionPublication
{
  BlockEmissionPublicationStatus Status{BlockEmissionPublicationStatus::Unsupported};
  BlockId Id{BLOCK_AIR};
  int PreviousEmission{};
  int Emission{};
  std::shared_ptr<const BlockDefinitionCatalog> PreviousCatalog;
  std::shared_ptr<const BlockDefinitionCatalog> CurrentCatalog;
};

class UBlockDefinitionStorage
{
public:
  UBlockDefinitionStorage() = default;
  /// Copies share the current immutable catalog; the copy gets its own
  /// revision so per-thread snapshot caches never confuse the two instances.
  UBlockDefinitionStorage(const UBlockDefinitionStorage &other)
      : Active(std::atomic_load_explicit(&other.Active,
                                         std::memory_order_acquire))
  {
  }
  UBlockDefinitionStorage &operator=(const UBlockDefinitionStorage &other)
  {
    if (this != &other)
    {
      Publish(std::atomic_load_explicit(&other.Active,
                                        std::memory_order_acquire));
    }
    return *this;
  }

  void Load(const std::string &modelsPath);
  void ReplaceAll(std::unordered_map<BlockId, BlockDefinition> byId,
                  std::unordered_map<std::string, BlockId> nameToId);
  /// Publish exactly one Lighting.Emission change if expected is still active.
  /// Allocation failures leave both the current catalog and its lineage intact.
  BlockEmissionPublication TryReplaceEmission(
      const std::shared_ptr<const BlockDefinitionCatalog> &expected,
      BlockId id, int emission);

  /// Thread-safe RCU snapshot; keep the shared_ptr while reading entries.
  std::shared_ptr<const BlockDefinitionCatalog> GetCatalogSnapshot() const;

  const BlockDefinition *GetById(BlockId Id) const;
  /// Same lookup via a per-thread snapshot cache (no shared_ptr atomic load).
  /// For per-block hot loops only (chunk commit); GetById keeps the original
  /// per-call snapshot semantics.
  const BlockDefinition *GetByIdFast(BlockId Id) const;
  const BlockDefinition *GetByName(const std::string &Name) const;
  static std::array<std::shared_ptr<const BlockDefinitionCatalog>,3> GetThreadReadSnapshots();
  static size_t ThreadReadInlineBytes();
  static void ReleaseThreadReads() noexcept;

private:
  friend class UBlockMergeRegistry;
  void PublishReplacement(std::unordered_map<BlockId, BlockDefinition> &&byId,
                          std::unordered_map<std::string, BlockId> &&nameToId,
                          std::size_t sourceUpper);
  struct ReadCaches {
    std::shared_ptr<const BlockDefinitionCatalog> byId,byName,fast;
    const UBlockDefinitionStorage *owner{nullptr};uint64_t revision{0};
  };
  static ReadCaches &ThreadReads();
  /// Globally unique id of the currently published catalog (changes on every
  /// publication) so per-thread snapshot caches can skip the shared_ptr
  /// atomic load on the hot GetById path.
  static uint64_t NextRevision();
  const std::shared_ptr<const BlockDefinitionCatalog> &
  ThreadSnapshot() const;
  void Publish(std::shared_ptr<const BlockDefinitionCatalog> catalog);
  static std::shared_ptr<const BlockDefinitionCatalog> MakeInitialCatalog();
  std::atomic<uint64_t> Revision{NextRevision()};
  // Published via atomic_load/store for cross-thread readers.
  mutable std::shared_ptr<const BlockDefinitionCatalog> Active{MakeInitialCatalog()};
};

} // namespace cutum

#endif
