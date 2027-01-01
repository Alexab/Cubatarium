#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "World/View/IUWorldCameraView.h"
#include "Game/Economy/TradeService.h"
#include "Game/Fishing/FishingService.h"
#include "World/Core/World.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/EncounterSpawner.h"
#include "World/Poi/WorldPoiRegistry.h"
#include "Creatures/Environment/CreatureTraverseQueries.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/WorldStreaming.h"
#include <algorithm>

namespace cutum
{

void UWorld::SetCreatureDefinitionStorage(
    std::shared_ptr<UCreatureDefinitionStorage> storage)
{
  Environment.SetCreatureDefinitionStorage(std::move(storage));
}

void UWorld::RegisterDefaultActivityAgents()
{
  Environment.RegisterDefaultActivityAgents();
}

std::optional<ControlledCreatureInfo>
UWorld::QueryControlledCreatureInfo() const
{
  return Environment.QueryControlledCreatureInfo();
}

std::vector<ControlledCreatureInfo>
UWorld::QueryPlayersInRadius(const glm::vec3 &center, float radius) const
{
  return Environment.QueryPlayersInRadius(center, radius);
}

std::vector<CreatureId> UWorld::CreaturesInRadius(const glm::vec3 &center,
                                                  float radius) const
{
  return Environment.CreaturesInRadius(center, radius);
}

std::optional<std::pair<CreatureId, float>>
UWorld::FindMountCreatureUnder(const glm::vec3 &feetPos,
                               const glm::vec3 &halfExtents,
                               CreatureId skipId) const
{
  return Environment.FindMountUnder(feetPos, halfExtents, skipId);
}

std::vector<CreatureNeighborView>
UWorld::QueryCreatureNeighborsOverlappingVolume(const CollisionVolume &vol,
                                                CreatureId skip_id) const
{
  return Environment.QueryCreatureNeighborsOverlappingVolume(vol, skip_id);
}

std::vector<CreatureNeighborView>
UWorld::QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                       CreatureId skip_id) const
{
  return Environment.QueryCreatureNeighborsInRadius(center, radius, skip_id);
}

bool UWorld::CreaturesClearAt(const glm::vec3 &body_origin,
                              const glm::vec3 &size_blocks,
                              CreatureId skip_id) const
{
  const CollisionVolume vol = CollisionVolumeFromBody(body_origin, size_blocks);
  return !CheckCreatureCollisionVolume(vol, skip_id);
}

std::optional<glm::vec3> UWorld::GetCreatureBodyOrigin(CreatureId id) const
{
  const UCreature *creature = GetCreature(id);
  if (!creature)
  {
    return std::nullopt;
  }
  return creature->GetBodyOrigin();
}

bool UWorld::CanCreatureOccupyAt(CreatureHabitat habitat,
                                 const glm::vec3 &bodyOrigin,
                                 const glm::vec3 &sizeBlocks) const
{
  return cutum::CanCreatureOccupyAt(*this, habitat, bodyOrigin, sizeBlocks);
}

bool UWorld::HabitatAllowsAt(CreatureHabitat habitat,
                             const glm::vec3 &bodyOrigin,
                             const glm::vec3 &sizeBlocks) const
{
  return cutum::HabitatAllowsAt(*this, habitat, bodyOrigin, sizeBlocks);
}

bool UWorld::HabitatAllowsMovementAt(CreatureHabitat habitat,
                                     const glm::vec3 &bodyOrigin,
                                     const glm::vec3 &sizeBlocks) const
{
  return cutum::HabitatAllowsMovementAt(*this, habitat, bodyOrigin, sizeBlocks);
}

bool UWorld::BlocksClearAt(const glm::vec3 &bodyOrigin,
                           const glm::vec3 &sizeBlocks) const
{
  return AreBlocksClearAt(*this, bodyOrigin, sizeBlocks);
}

std::optional<CreatureSurfaceBelow>
UWorld::SurfaceBelow(const glm::vec3 &position) const
{
  constexpr int kDepth = 48;
  const UBlockRegistry &registry = GetBlockRegistry();
  glm::ivec3 cell = WorldPosToBlock(position);
  for (int n = 0; n < kDepth; ++n, --cell.y)
  {
    const BlockId id = GetBlockWorld().GetBlock(cell);
    if (id == BLOCK_AIR)
    {
      continue;
    }
    if (registry.IsLiquid(id))
    {
      return CreatureSurfaceBelow{BlockTopY(cell.y), true};
    }
    if (registry.BlocksMovement(id))
    {
      return CreatureSurfaceBelow{BlockTopY(cell.y), false};
    }
  }
  return std::nullopt;
}

CreatureSurroundings
UWorld::SampleSurroundings(const glm::vec3 &bodyOrigin,
                           const glm::vec3 &sizeBlocks) const
{
  const EnvironmentSample env =
      ProbeEnvironmentAtMemoized(*this, bodyOrigin, sizeBlocks);
  return {env.inWater, env.headInWater, env.inLava, env.onSolidGround};
}

std::optional<glm::vec3> UWorld::FindRefuge(CreatureHabitat habitat,
                                            const glm::vec3 &bodyOrigin,
                                            const glm::vec3 &sizeBlocks) const
{
  const bool land = habitat == CreatureHabitat::Terrestrial;
  const int reach = land ? 16 : 6;
  static const glm::vec2 kRays[] = {
      {1.f, 0.f},        {-1.f, 0.f},        {0.f, 1.f},
      {0.f, -1.f},       {0.707f, 0.707f},   {-0.707f, 0.707f},
      {0.707f, -0.707f}, {-0.707f, -0.707f}};
  // A swimmer gets its feet about a block above where they are now; a higher
  // bank only counts if there is no lower one in reach.
  constexpr float kClimb = 1.3f;
  std::optional<glm::vec3> highBank;
  // Rings outwards: the first hit is the nearest.
  for (int ring = 1; ring <= reach; ++ring)
  {
    for (const glm::vec2 &ray : kRays)
    {
      const glm::vec3 at =
          bodyOrigin + glm::vec3(ray.x * ring, land ? 2.f : 0.5f, ray.y * ring);
      const auto surface = SurfaceBelow(at);
      if (!surface)
      {
        continue;
      }
      if (!land)
      {
        const auto kind = habitat == CreatureHabitat::Lava;
        const CreatureSurroundings there = SampleSurroundings(
            glm::vec3(at.x, surface->y - 0.6f, at.z), glm::vec3(0.4f));
        if (surface->fluid && (kind ? there.inLava : there.inWater) &&
            surface->y > bodyOrigin.y - 4.f)
        {
          return glm::vec3(at.x, surface->y, at.z);
        }
        continue;
      }
      const glm::vec3 stand(at.x, surface->y, at.z);
      if (!surface->fluid && surface->y > bodyOrigin.y - 2.f &&
          CanCreatureStandAt(*this, stand, sizeBlocks))
      {
        if (surface->y <= bodyOrigin.y + kClimb)
        {
          return stand;
        }
        if (!highBank)
        {
          highBank = stand;
        }
      }
    }
  }
  return highBank;
}

std::optional<ForageSpot> UWorld::FindForage(const CreatureDiet &diet,
                                             const glm::vec3 &position,
                                             float radius) const
{
  return GetCreatureEcology().FindForage(*this, diet, position, radius);
}

float UWorld::GetTimeOfDayNormalized() const
{
  return Atmosphere.GetState().TimeOfDayNormalized;
}

bool UWorld::IsStormyWeather() const
{
  const auto weather = Atmosphere.GetState().Weather;
  return weather == WorldWeatherType::Rain ||
         weather == WorldWeatherType::Storm ||
         weather == WorldWeatherType::Snow;
}

std::optional<glm::vec3>
UWorld::FindNearestDroppedItem(const glm::vec3 &origin, float radius) const
{
  if (radius <= 0.f)
    return std::nullopt;
  const float rSq = radius * radius;
  std::optional<glm::vec3> best;
  float bestDistSq = rSq;
  for (const auto &item : GetItemSystem().GetActiveItems())
  {
    if (item.carrierId != 0 || item.flying || item.arrow)
      continue;
    const glm::vec3 d = item.position - origin;
    const float distSq = d.x * d.x + d.y * d.y + d.z * d.z;
    if (distSq <= bestDistSq)
    {
      bestDistSq = distSq;
      best = item.position;
    }
  }
  return best;
}

std::optional<glm::ivec3> UWorld::FindNearestBlockByName(
    const glm::vec3 &origin, int radiusXZ, int radiusY,
    const std::vector<std::string> &blockNames) const
{
  if (blockNames.empty() || radiusXZ <= 0)
    return std::nullopt;
  std::vector<BlockId> wanted;
  wanted.reserve(blockNames.size());
  for (const auto &name : blockNames)
  {
    const BlockId id = GetBlockRegistry().GetIdByTypeName(name);
    if (id != BLOCK_AIR)
      wanted.push_back(id);
  }
  if (wanted.empty())
    return std::nullopt;
  const glm::ivec3 center(static_cast<int>(std::floor(origin.x)),
                          static_cast<int>(std::floor(origin.y)),
                          static_cast<int>(std::floor(origin.z)));
  std::optional<glm::ivec3> best;
  int bestDistSq = (std::numeric_limits<int>::max)();
  const int rXZ = std::clamp(radiusXZ, 1, 20);
  const int rY = std::clamp(radiusY, 1, 6);
  for (int dy = -rY; dy <= rY; ++dy)
  {
    for (int dx = -rXZ; dx <= rXZ; ++dx)
    {
      for (int dz = -rXZ; dz <= rXZ; ++dz)
      {
        const int d2 = dx * dx + dy * dy + dz * dz;
        if (d2 >= bestDistSq)
          continue;
        const glm::ivec3 pos = center + glm::ivec3(dx, dy, dz);
        const BlockId b = GetBlockWorld().GetBlock(pos);
        if (std::find(wanted.begin(), wanted.end(), b) != wanted.end())
        {
          bestDistSq = d2;
          best = pos;
        }
      }
    }
  }
  return best;
}

bool UWorld::IsWithinActivityRange(const glm::vec3 &body_origin) const
{
  const std::optional<ControlledCreatureInfo> controlled =
      QueryControlledCreatureInfo();
  if (controlled)
  {
    const glm::vec3 delta = body_origin - controlled->eyePosition;
    const float dist_sq = delta.x * delta.x + delta.z * delta.z;
    // Brain activity may lead the fog horizon slightly (hysteresis, +16),
    // but must be based on the same visible world the fog uses — a tighter
    // fog render distance used to leave brains chasing targets the player
    // cannot see yet.
    const int visible_rd =
        std::min(GetEffectiveRenderDistance(), GetEffectiveFogRenderDistance());
    const float activity_radius =
        static_cast<float>(visible_rd * CHUNK_SIZE) + 16.0f;
    if (dist_sq <= activity_radius * activity_radius)
    {
      return true;
    }
  }
  if (!Streaming || !Streaming->HasStreamer() ||
      !Streaming->IsStreamingEnabled())
  {
    return true;
  }
  const UCreature *controlled_creature = Environment.GetControlledCreature();
  const auto camera = GetCurrentCameraView();
  if (!controlled_creature || !camera)
  {
    return true;
  }
  const glm::vec3 eyePos = camera->GetPosition();
  float feetY = FeetYFromEye(eyePos, controlled_creature->GetEyeOffset().y);
  if (!camera->GetFreeMove() && camera->HasAnchoredFeet())
  {
    feetY = BoundsFeetY(controlled_creature->GetBodyOrigin());
  }
  const glm::ivec3 feetBlock =
      WorldPosToBlock(glm::vec3(eyePos.x, feetY + 0.01f, eyePos.z));
  const PlayerCapsule cap = camera->GetPlayerCapsule();
  return Streaming->GetStreamer()->IsPositionInActiveRing(
      body_origin, feetBlock, eyePos, cap);
}

void UWorld::SetActivityTickHz(float hz)
{
  const float clamped_hz = std::max(hz, 1.0f);
  Environment.GetActivityDirector().SetActivityTickInterval(1.0f / clamped_hz);
}

void UWorld::SetCreatureSchedulerEnabled(bool enabled)
{
  CreatureSchedulerEnabled = enabled;
  Environment.GetActivityDirector().SetDistanceStridesEnabled(enabled);
}

void UWorld::ClearCreaturesAndUsers()
{
  Environment.ClearCreatures();
  BlockStates.Clear();
  ActiveDialogNpcs.clear();
  PendingHudMessages.clear();
  if (PoiRegistry)
    PoiRegistry->Clear();
  if (DormantBotStore)
    DormantBotStore->Clear();
  if (EncounterSpawner)
    EncounterSpawner->Reset(WorldSeed);
  if (TradeService)
    TradeService->Clear();
  if (FishingService)
    FishingService->Clear();
  CurrentUserName.clear();
  Users.clear();
}

void UWorld::SetSkinDefinitionStorage(
    std::shared_ptr<USkinDefinitionStorage> storage)
{
  Environment.SetSkinDefinitionStorage(std::move(storage));
}

UCreature *UWorld::GetCreature(CreatureId id)
{
  return Environment.GetCreature(id);
}

const UCreature *UWorld::GetCreature(CreatureId id) const
{
  return Environment.GetCreature(id);
}

UCreature *UWorld::GetControlledCreature()
{
  return Environment.GetControlledCreature();
}

const UCreature *UWorld::GetControlledCreature() const
{
  return Environment.GetControlledCreature();
}

UCreature *UWorld::GetPlayerCreature()
{
  return Environment.GetPlayerCreature();
}

const UCreature *UWorld::GetPlayerCreature() const
{
  return Environment.GetPlayerCreature();
}

bool UWorld::SetControlledCreature(CreatureId id)
{
  if (!GetCreature(id))
    return false;
  if (auto *previous = GetControlledCreature();
      previous && previous->GetId() != id)
    GetItemSystem().ReleaseCarrier(*this, previous->GetId());
  const auto result = Environment.SetControlledCreature(id);
  if (result)
    if (auto *creature = GetControlledCreature())
      creature->GetInventory().SetCreative(GetGameMode() ==
                                           WorldGameMode::Creative);
  return result;
}

void UWorld::ApplyLocomotionDefinitionToCamera(
    IUWorldCameraView &camera, const CreatureDefinition &def) const
{
  camera.ApplyCreatureLocomotion(def.locomotion, def.bounds, def.eyeHeight);
}

glm::vec3 UWorld::ResolveControlledDefaultEyeOffset() const
{
  const PlayerCapsule fallback = PlayerCapsule::Standing();
  float eye_height = fallback.eyeHeight;
  if (const auto &storage = GetCreatureDefinitionStorage())
  {
    std::string species_id = storage->GetControlledDefaultSpeciesId();
    if (species_id.empty())
    {
      species_id = "human";
    }
    if (const CreatureDefinition *def = storage->Get(species_id))
    {
      eye_height = def->eyeHeight;
    }
  }
  return glm::vec3(0.0f, eye_height, 0.0f);
}

void UWorld::SnapCreatureFeetToGround(UCreature &creature) const
{
  Environment.SnapCreatureFeetToGround(creature);
}

CreatureId UWorld::SpawnCreature(const std::string &speciesId,
                                 const glm::vec3 &bodyOrigin,
                                 const std::string &skinId,
                                 CreatureSpawnSource source)
{
  return Environment.SpawnCreature(speciesId, bodyOrigin, skinId, source);
}

void UWorld::RemoveCreature(CreatureId id)
{
  if (BreakService)
    BreakService->CancelForCreature(id);
  ActiveDialogNpcs.erase(id);
  if (FishingService)
    FishingService->Cancel(id);
  if (auto *creature = GetCreature(id);
      creature && creature->GetVitals().health <= 0)
    GetItemSystem().HandleDeath(*this, *creature);
  Environment.RemoveCreature(id);
}

uint64_t UWorld::GetCreatureGeneration() const
{
  return Environment.GetCreatureGeneration();
}

void UWorld::ForEachCreature(const std::function<void(UCreature &)> &fn)
{
  Environment.ForEachCreature(fn);
}

void UWorld::ForEachCreature(
    const std::function<void(const UCreature &)> &fn) const
{
  Environment.ForEachCreature(fn);
}

std::string UWorld::ResolveAnimationTypeId(const UCreature &creature) const
{
  return Environment.ResolveAnimationTypeId(creature);
}

const CreatureDefinition *
UWorld::GetCreatureDefinition(const std::string &typeId) const
{
  return Environment.GetCreatureDefinition(typeId);
}

ResolvedCreatureAppearance
UWorld::GetResolvedAppearance(const UCreature &creature) const
{
  return Environment.GetResolvedAppearance(creature);
}

std::shared_ptr<const ResolvedCreatureAppearance>
UWorld::GetResolvedAppearanceShared(const UCreature &creature) const
{
  return Environment.GetResolvedAppearanceShared(creature);
}

std::string UWorld::GetEffectiveAppearanceSkinId(const UCreature &creature) const
{
  return Environment.GetEffectiveAppearanceSkinId(creature);
}

bool UWorld::SpawnCreatureByView(const std::string &speciesId)
{
  return Environment.SpawnCreatureByView(speciesId);
}

bool UWorld::CanSpawnCreatureByView(const std::string &speciesId)
{
  return Environment.CanSpawnCreatureByView(speciesId);
}

std::string UWorld::GetCreatureSpawnBlockedHint(const std::string &speciesId)
{
  return Environment.GetCreatureSpawnBlockedHint(speciesId);
}

std::optional<CreatureId> UWorld::PickCreatureByView(const glm::vec3 &eye,
                                                     const glm::vec3 &front,
                                                     float maxDistance) const
{
  return Environment.PickCreatureByView(eye, front, maxDistance);
}

bool UWorld::TryApplySkin(CreatureId target, const std::string &skinId,
                          std::string *outError)
{
  return Environment.TryApplySkin(target, skinId, outError);
}

void UWorld::LinkUsersToPlayerCreatures()
{
  Environment.LinkUsersToPlayerCreatures(Users);
}

void UWorld::ResetCreaturesBeforeEntityLoad()
{
  Environment.ResetBeforeEntityLoad();
}

void UWorld::LoadCreatures(const std::string &file_name)
{
  try { Environment.LoadCreatures(file_name); }
  catch (...) { OwnershipWriteBlocked = true; throw; }
}

void UWorld::SaveCreatures(const std::string &file_name)
{
  Environment.SaveCreatures(file_name);
}

std::optional<glm::vec3>
UWorld::FindNearestWaterShore(const glm::vec3 &origin, int radiusXZ) const
{
  const int r = std::clamp(radiusXZ, 2, 24);
  const int ox = static_cast<int>(std::floor(origin.x));
  const int oy = static_cast<int>(std::floor(origin.y));
  const int oz = static_cast<int>(std::floor(origin.z));
  const auto &reg = GetBlockRegistry();
  const auto &bw = GetBlockWorld();
  std::optional<glm::vec3> best;
  float bestDistSq = static_cast<float>(r * r + 1);
  for (int dx = -r; dx <= r; dx += 2)
  {
    for (int dz = -r; dz <= r; dz += 2)
    {
      for (int dy = -2; dy <= 2; ++dy)
      {
        const glm::ivec3 waterPos(ox + dx, oy + dy, oz + dz);
        if (!reg.IsLiquid(bw.GetBlock(waterPos)))
          continue;
        // Look for an adjacent solid standable shoreline or dock block.
        static constexpr glm::ivec2 kOff[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const auto &o : kOff)
        {
          const glm::ivec3 stand(waterPos.x + o.x, waterPos.y, waterPos.z + o.y);
          const glm::ivec3 air1(stand.x, stand.y + 1, stand.z);
          const glm::ivec3 air2(stand.x, stand.y + 2, stand.z);
          if (reg.BlocksMovement(bw.GetBlock(stand)) &&
              !reg.BlocksMovement(bw.GetBlock(air1)) &&
              !reg.BlocksMovement(bw.GetBlock(air2)))
          {
            const glm::vec3 candidate(static_cast<float>(stand.x),
                                      static_cast<float>(stand.y) + 1.0f,
                                      static_cast<float>(stand.z));
            const float d2 =
                (candidate.x - origin.x) * (candidate.x - origin.x) +
                (candidate.z - origin.z) * (candidate.z - origin.z);
            if (d2 < bestDistSq)
            {
              bestDistSq = d2;
              best = candidate;
            }
          }
        }
      }
    }
  }
  return best;
}

} // namespace cutum
