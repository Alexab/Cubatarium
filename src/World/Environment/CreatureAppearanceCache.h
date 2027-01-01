#ifndef CREATUREAPPEARANCECACHE_H
#define CREATUREAPPEARANCECACHE_H

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace cutum
{

class UCreature;
class UCreatureDefinitionStorage;
class USkinDefinitionStorage;
class UUser;
struct ResolvedCreatureAppearance;

/// Cached resolved creature appearance keyed by "(species, skin, human-key)",
/// validated against definition and skin storage revisions/pointers so reloads
/// drop stale entries automatically.
class UCreatureAppearanceCache
{
  friend class ActorStorageCensus;

public:
  std::string ResolveAnimationTypeId(
      const UCreature &creature, const UUser *currentUser,
      const UCreatureDefinitionStorage *creatureDefs = nullptr) const;
  std::string GetEffectiveAppearanceSkinId(
      const UCreature &creature,
      const UCreatureDefinitionStorage *creatureDefs,
      const USkinDefinitionStorage *skinDefs, const UUser *currentUser) const;
  ResolvedCreatureAppearance GetResolvedAppearance(
      const UCreature &creature,
      const UCreatureDefinitionStorage *creatureDefs,
      const USkinDefinitionStorage *skinDefs, const UUser *currentUser) const;
  std::shared_ptr<const ResolvedCreatureAppearance>
  GetResolvedAppearanceShared(const UCreature &creature,
                              const UCreatureDefinitionStorage *creatureDefs,
                              const USkinDefinitionStorage *skinDefs,
                              const UUser *currentUser) const;
  void Invalidate() const;

private:
  mutable std::unordered_map<std::string,
                             std::shared_ptr<const ResolvedCreatureAppearance>>
      Entries;
  /// Reused key buffer: the lookup runs per visible creature per frame.
  mutable std::string AppearanceKeyScratch;
  mutable uint64_t DefsRevision{0};
  mutable uint64_t SkinsRevision{0};
  mutable const UCreatureDefinitionStorage *DefsPtr{nullptr};
  mutable const USkinDefinitionStorage *SkinsPtr{nullptr};
};

} // namespace cutum

#endif // CREATUREAPPEARANCECACHE_H
