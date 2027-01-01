#include "World/Environment/CreatureAppearanceCache.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Player/User.h"
#include "Creatures/Visual/CreatureAppearance.h"

namespace cutum
{

namespace
{

const std::string &RequestedCreatureSkin(const UCreature &creature,
                                         const UUser *user)
{
  if (user)
  {
    if (!user->GetSelectedSkinId().empty())
    {
      return user->GetSelectedSkinId();
    }
    return user->GetSelectedAppearanceTypeId();
  }
  return creature.GetSkinId();
}

} // namespace

std::string UCreatureAppearanceCache::ResolveAnimationTypeId(
    const UCreature &creature, const UUser *currentUser,
    const UCreatureDefinitionStorage *creatureDefs) const
{
  if (creature.IsPlayerCharacter() && currentUser)
  {
    const std::string &appearance = currentUser->GetSelectedAppearanceTypeId();
    if (!appearance.empty() &&
        (!creatureDefs || creatureDefs->Get(appearance) != nullptr))
    {
      return appearance;
    }
  }
  return creature.GetTypeId();
}

std::string UCreatureAppearanceCache::GetEffectiveAppearanceSkinId(
    const UCreature &creature, const UCreatureDefinitionStorage *creatureDefs,
    const USkinDefinitionStorage *skinDefs, const UUser *currentUser) const
{
  if (!creatureDefs)
  {
    return creature.GetSkinId();
  }
  const UUser *user =
      creature.GetSkinId().empty() && creature.IsPlayerCharacter() ? currentUser
                                                                 : nullptr;
  const std::string &skinId = RequestedCreatureSkin(creature, user);
  if (creatureDefs->Get(creature.GetTypeId()) &&
      FindCreatureVisualSkin(skinDefs, creature.GetTypeId(), skinId))
  {
    return skinId;
  }
  return {};
}

ResolvedCreatureAppearance UCreatureAppearanceCache::GetResolvedAppearance(
    const UCreature &creature, const UCreatureDefinitionStorage *creatureDefs,
    const USkinDefinitionStorage *skinDefs, const UUser *currentUser) const
{
  const auto shared =
      GetResolvedAppearanceShared(creature, creatureDefs, skinDefs, currentUser);
  return shared ? *shared : ResolvedCreatureAppearance{};
}

std::shared_ptr<const ResolvedCreatureAppearance>
UCreatureAppearanceCache::GetResolvedAppearanceShared(
    const UCreature &creature, const UCreatureDefinitionStorage *creatureDefs,
    const USkinDefinitionStorage *skinDefs, const UUser *currentUser) const
{
  if (!creatureDefs)
  {
    return nullptr;
  }
  const uint64_t defsRevision =
      creatureDefs->Revision.load(std::memory_order_relaxed);
  const uint64_t skinsRevision =
      skinDefs ? skinDefs->Revision.load(std::memory_order_relaxed) : 0;
  if (defsRevision != DefsRevision || skinsRevision != SkinsRevision ||
      creatureDefs != DefsPtr || skinDefs != SkinsPtr)
  {
    Entries.clear();
    DefsRevision = defsRevision;
    SkinsRevision = skinsRevision;
    DefsPtr = creatureDefs;
    SkinsPtr = skinDefs;
  }
  const UUser *user =
      creature.GetSkinId().empty() && creature.IsPlayerCharacter() ? currentUser
                                                                 : nullptr;
  const std::string &skinId = RequestedCreatureSkin(creature, user);
  // Resolving rebuilds part lists with storage lookups; cache per
  // (species, effective skin) — the key is built in a reused buffer and the
  // hit is shared, not copied.
  AppearanceKeyScratch.assign(creature.GetTypeId());
  AppearanceKeyScratch += '\x1f';
  AppearanceKeyScratch += skinId;
  if (creature.GetTypeId() == "human" || creature.GetTypeId() == "bot")
  {
    AppearanceKeyScratch += '\x1f' + creature.GetHumanAppearance().Key();
  }
  if (const auto it = Entries.find(AppearanceKeyScratch); it != Entries.end())
  {
    return it->second;
  }
  static const USkinDefinitionStorage kNoSkins;
  const USkinDefinitionStorage &skinStorage = skinDefs ? *skinDefs : kNoSkins;
  auto resolved = std::make_shared<const ResolvedCreatureAppearance>(
      ResolveCreatureAppearance(*creatureDefs, skinStorage,
                                creature.GetTypeId(), skinId,
                                creature.GetHumanAppearance()));
  Entries[AppearanceKeyScratch] = resolved;
  return resolved;
}

void UCreatureAppearanceCache::Invalidate() const
{
  Entries.clear();
  DefsRevision = 0;
  SkinsRevision = 0;
  DefsPtr = nullptr;
  SkinsPtr = nullptr;
}

} // namespace cutum
