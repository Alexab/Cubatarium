#include "World/Environment/CreatureRegistry.h"
#include "World/Math/CollisionVolume.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <unordered_set>

namespace cutum
{

namespace
{

constexpr float kProbeTtlSec = 0.2f;
constexpr size_t kProbeMemoMaxEntries = 8192;

uint64_t NextCreatureGeneration()
{
  static std::atomic<uint64_t> counter{0};
  return ++counter;
}

int32_t QuantizeProbeCoord(float v)
{
  return static_cast<int32_t>(std::floor(v * 4.0f));
}

} // namespace

UCreatureRegistry::UCreatureRegistry()
    : CreatureGeneration(NextCreatureGeneration())
{
}

void UCreatureRegistry::AdvanceNextCreatureId(CreatureId minNext)
{
  NextCreatureId = std::max(NextCreatureId, minNext);
}

UCreature *UCreatureRegistry::GetCreature(CreatureId id)
{
  if (CreatureRemovals.IsPending(id))
  {
    return nullptr;
  }
  const auto it = Creatures.find(id);
  return it != Creatures.end() ? it->second.get() : nullptr;
}

const UCreature *UCreatureRegistry::GetCreature(CreatureId id) const
{
  if (CreatureRemovals.IsPending(id))
  {
    return nullptr;
  }
  const auto it = Creatures.find(id);
  return it != Creatures.end() ? it->second.get() : nullptr;
}

UCreature *UCreatureRegistry::GetControlledCreature()
{
  return GetCreature(ControlledCreatureId);
}

const UCreature *UCreatureRegistry::GetControlledCreature() const
{
  return GetCreature(ControlledCreatureId);
}

UCreature *UCreatureRegistry::GetPlayerCreature()
{
  return GetCreature(PlayerCreatureId);
}

const UCreature *UCreatureRegistry::GetPlayerCreature() const
{
  return GetCreature(PlayerCreatureId);
}

void UCreatureRegistry::SetPlayerCreatureId(CreatureId id)
{
  PlayerCreatureId = id;
  if (id != 0)
  {
    PlayerCreatureIds.insert(id);
  }
}

void UCreatureRegistry::AddPlayerCreatureId(CreatureId id)
{
  if (id != 0)
  {
    PlayerCreatureIds.insert(id);
    if (PlayerCreatureId == 0)
    {
      PlayerCreatureId = id;
    }
  }
}

void UCreatureRegistry::RemovePlayerCreatureId(CreatureId id)
{
  PlayerCreatureIds.erase(id);
  if (PlayerCreatureId == id)
  {
    PlayerCreatureId =
        PlayerCreatureIds.empty() ? 0 : *PlayerCreatureIds.begin();
  }
}

void UCreatureRegistry::Insert(CreatureId id,
                               std::unique_ptr<UCreature> creature)
{
  if (creature && creature->IsPlayerCharacter())
  {
    AddPlayerCreatureId(id);
  }
  Creatures[id] = std::move(creature);
}

bool UCreatureRegistry::MarkRemoved(CreatureId id)
{
  RemovePlayerCreatureId(id);
  if (ControlledCreatureId == id)
  {
    ControlledCreatureId = PlayerCreatureId;
  }
  if (Creatures.find(id) == Creatures.end() || CreatureRemovals.IsPending(id))
  {
    return false;
  }
  CreatureSpatialIndex.Remove(id);
  if (CreatureRemovals.IsIterating())
  {
    // Killed inside a creature loop (melee in the NPC tick): erasing now
    // would destroy a map entry mid-iteration.
    CreatureRemovals.Defer(id);
    return true;
  }
  Creatures.erase(id);
  return true;
}

void UCreatureRegistry::FlushPendingRemovals()
{
  if (CreatureRemovals.IsIterating())
  {
    return;
  }
  for (const CreatureId id : CreatureRemovals.TakePending())
  {
    Creatures.erase(id);
  }
}

void UCreatureRegistry::ForEach(const std::function<void(UCreature &)> &fn)
{
  CreatureRemovals.BeginIteration();
  for (auto &entry : Creatures)
  {
    if (entry.second && !CreatureRemovals.IsPending(entry.first))
    {
      fn(*entry.second);
    }
  }
  if (CreatureRemovals.EndIteration())
  {
    FlushPendingRemovals();
  }
}

void UCreatureRegistry::ForEach(
    const std::function<void(const UCreature &)> &fn) const
{
  CreatureRemovals.BeginIteration();
  for (const auto &entry : Creatures)
  {
    if (entry.second && !CreatureRemovals.IsPending(entry.first))
    {
      fn(*entry.second);
    }
  }
  // A removal requested here waits for the next non-const iteration or an
  // explicit FlushPendingRemovals.
  CreatureRemovals.EndIteration();
}

void UCreatureRegistry::Clear()
{
  CreatureRemovals.Clear();
  Creatures.clear();
  CreatureGeneration = NextCreatureGeneration();
  EnvironmentProbeMemo.clear();
  CreatureSpatialIndex.Clear();
  CreatureSpatialIndexReady = false;
  NextCreatureId = 1;
  PlayerCreatureId = 0;
  PlayerCreatureIds.clear();
  ControlledCreatureId = 0;
}

void UCreatureRegistry::SyncSpatialIndex()
{
  std::unordered_set<CreatureId> alive;
  ForEach(
      [&](const UCreature &creature)
      {
        if (creature.ExternalMotion)
        {
          return;
        }
        const CreatureId id = creature.GetId();
        alive.insert(id);
        const CollisionVolume vol = creature.GetCollisionVolume();
        CreatureSpatialIndex.Upsert(id, creature.GetBodyOrigin(),
                                    vol.halfExtents);
      });
  CreatureSpatialIndex.PruneExcept(alive);
  CreatureSpatialIndexReady = true;
}

void UCreatureRegistry::UpdateInSpatialIndex(const UCreature &creature)
{
  if (creature.ExternalMotion)
  {
    CreatureSpatialIndex.Remove(creature.GetId());
    return;
  }
  const CollisionVolume vol = creature.GetCollisionVolume();
  CreatureSpatialIndex.Upsert(creature.GetId(), creature.GetBodyOrigin(),
                              vol.halfExtents);
  CreatureSpatialIndexReady = true;
}

void UCreatureRegistry::RemoveFromSpatialIndex(CreatureId id)
{
  CreatureSpatialIndex.Remove(id);
}

std::optional<ControlledCreatureInfo>
UCreatureRegistry::QueryControlledCreatureInfo() const
{
  if (ControlledCreatureId == 0)
  {
    return std::nullopt;
  }
  const UCreature *controlled = GetControlledCreature();
  if (!controlled)
  {
    return std::nullopt;
  }
  ControlledCreatureInfo info;
  info.Id = ControlledCreatureId;
  info.eyePosition = controlled->GetEyePosition();
  info.bodyOrigin = controlled->GetBodyOrigin();
  const CreatureLocomotionFacts &facts = controlled->GetLocomotionFacts();
  info.gait = facts.state == LocomotionState::Crouch ? PlayerGait::Crouch
              : facts.state == LocomotionState::Run  ? PlayerGait::Sprint
              : facts.horizontalSpeed > 0.3f         ? PlayerGait::Walk
                                                     : PlayerGait::Still;
  return info;
}

std::vector<ControlledCreatureInfo>
UCreatureRegistry::QueryPlayersInRadius(const glm::vec3 &center,
                                        float radius) const
{
  std::vector<ControlledCreatureInfo> out;
  const float radiusSq = radius * radius;
  const auto appendIfPlayerInRadius = [&](CreatureId id)
  {
    const UCreature *player = GetCreature(id);
    if (!player || !player->IsPlayerCharacter())
    {
      return;
    }
    const glm::vec3 origin = player->GetBodyOrigin();
    const glm::vec3 delta = origin - center;
    if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z > radiusSq)
    {
      return;
    }
    ControlledCreatureInfo info;
    info.Id = id;
    info.eyePosition = player->GetEyePosition();
    info.bodyOrigin = origin;
    const CreatureLocomotionFacts &facts = player->GetLocomotionFacts();
    info.gait = facts.state == LocomotionState::Crouch ? PlayerGait::Crouch
                : facts.state == LocomotionState::Run  ? PlayerGait::Sprint
                : facts.horizontalSpeed > 0.3f         ? PlayerGait::Walk
                                                       : PlayerGait::Still;
    out.push_back(info);
  };
  for (const CreatureId pid : PlayerCreatureIds)
  {
    appendIfPlayerInRadius(pid);
  }
  if (out.empty() && ControlledCreatureId != 0 &&
      PlayerCreatureIds.count(ControlledCreatureId) == 0)
  {
    if (const auto info = QueryControlledCreatureInfo())
    {
      const glm::vec3 delta = info->bodyOrigin - center;
      if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z <= radiusSq)
      {
        out.push_back(*info);
      }
    }
  }
  return out;
}

std::vector<CreatureId>
UCreatureRegistry::CreaturesInRadius(const glm::vec3 &center,
                                     float radius) const
{
  if (CreatureSpatialIndexReady)
  {
    auto raw = CreatureSpatialIndex.QueryRadius(center, radius, 0);
    raw.erase(std::remove_if(raw.begin(), raw.end(),
                             [&](CreatureId id)
                             {
                               const UCreature *c = GetCreature(id);
                               return !c || c->IsPlayerCharacter();
                             }),
              raw.end());
    return raw;
  }
  std::vector<CreatureId> out;
  const float radius_sq = radius * radius;
  ForEach(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.ExternalMotion)
        {
          return;
        }
        const glm::vec3 delta = creature.GetBodyOrigin() - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          out.push_back(creature.GetId());
        }
      });
  return out;
}

std::vector<CreatureNeighborView>
UCreatureRegistry::QueryNeighborsOverlappingVolume(const CollisionVolume &vol,
                                                   CreatureId skip_id) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.QueryNeighborsOverlappingVolume(vol, skip_id);
  }
  std::vector<CreatureNeighborView> out;
  for (const auto &entry : Creatures)
  {
    if (entry.first == skip_id || CreatureRemovals.IsPending(entry.first))
    {
      continue;
    }
    const CollisionVolume other = entry.second->GetCollisionVolume();
    if (AabbOverlap(vol.center, vol.halfExtents, other.center,
                    other.halfExtents))
    {
      CreatureNeighborView view;
      view.Id = entry.first;
      view.bodyOrigin = entry.second->GetBodyOrigin();
      out.push_back(view);
    }
  }
  return out;
}

bool UCreatureRegistry::AnyVolumeOverlapsExcluding(const CollisionVolume &vol,
                                                   CreatureId skipA,
                                                   CreatureId skipB) const
{
  for (const CreatureNeighborView &neighbor :
       QueryNeighborsOverlappingVolume(vol, skipA))
  {
    if (neighbor.Id == skipB)
    {
      continue;
    }
    return true;
  }
  return false;
}

void UCreatureRegistry::QueryOverlappingNonPlayerVolumes(
    const CollisionVolume &vol, CreatureId skipCreatureId,
    CreatureId skipSecondId, std::vector<CreatureCollisionBox> &out) const
{
  out.clear();
  for (const CreatureNeighborView &neighbor :
       QueryNeighborsOverlappingVolume(vol, skipCreatureId))
  {
    if (neighbor.Id == skipSecondId)
    {
      continue;
    }
    const UCreature *other = GetCreature(neighbor.Id);
    if (!other || other->IsPlayerCharacter())
    {
      continue;
    }
    out.push_back({neighbor.Id, other->GetCollisionVolume()});
  }
}

bool UCreatureRegistry::CheckCreatureCollisionVolume(
    const CollisionVolume &vol, CreatureId skipCreatureId) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.AnyCreatureVolumeOverlaps(vol, skipCreatureId);
  }
  for (const auto &entry : Creatures)
  {
    if (entry.first == skipCreatureId)
    {
      continue;
    }
    const CollisionVolume other = entry.second->GetCollisionVolume();
    if (AabbOverlap(vol.center, vol.halfExtents, other.center,
                    other.halfExtents))
    {
      return true;
    }
  }
  return false;
}

std::optional<std::pair<CreatureId, float>>
UCreatureRegistry::FindMountUnder(const glm::vec3 &feetPos,
                                  const glm::vec3 &halfExtents,
                                  CreatureId skipId) const
{
  constexpr float kMinMountHeightBlocks = 0.3f;
  constexpr float kMinMountWidthBlocks = 0.3f;
  constexpr float kMountTopToleranceDown = 0.6f;
  constexpr float kMountTopToleranceUp = 0.5f;

  CollisionVolume riderVol;
  riderVol.center = feetPos + glm::vec3(0.f, halfExtents.y, 0.f);
  riderVol.halfExtents = halfExtents;
  CollisionVolume queryVol = riderVol;
  queryVol.halfExtents.y += kMountTopToleranceDown * 0.5f;
  queryVol.center.y -= kMountTopToleranceDown * 0.5f;
  std::optional<std::pair<CreatureId, float>> best;
  for (const CreatureNeighborView &neighbor :
       QueryNeighborsOverlappingVolume(queryVol, skipId))
  {
    const UCreature *candidate = GetCreature(neighbor.Id);
    if (!candidate || candidate->IsPlayerCharacter() ||
        candidate->IsPossessed())
    {
      continue;
    }
    const CollisionVolume body = candidate->GetCollisionVolume();
    if (body.halfExtents.y * 2.f < kMinMountHeightBlocks ||
        std::max(body.halfExtents.x, body.halfExtents.z) * 2.f <
            kMinMountWidthBlocks)
    {
      continue;
    }
    const float backY = body.center.y + body.halfExtents.y;
    if (backY < feetPos.y - kMountTopToleranceDown ||
        backY > feetPos.y + kMountTopToleranceUp)
    {
      continue;
    }
    const float overlapX = riderVol.halfExtents.x + body.halfExtents.x -
                           std::abs(riderVol.center.x - body.center.x);
    const float overlapZ = riderVol.halfExtents.z + body.halfExtents.z -
                           std::abs(riderVol.center.z - body.center.z);
    if (overlapX < 0.05f || overlapZ < 0.05f)
    {
      continue;
    }
    if (!best || backY > best->second)
    {
      best = std::make_pair(neighbor.Id, backY);
    }
  }
  return best;
}

std::vector<CreatureNeighborView>
UCreatureRegistry::QueryNeighborsInRadius(const glm::vec3 &center, float radius,
                                          CreatureId skip_id) const
{
  if (CreatureSpatialIndexReady)
  {
    auto raw = CreatureSpatialIndex.QueryNeighbors(center, radius, skip_id);
    raw.erase(std::remove_if(raw.begin(), raw.end(),
                             [&](const CreatureNeighborView &n)
                             {
                               const UCreature *c = GetCreature(n.Id);
                               return !c || c->IsPlayerCharacter();
                             }),
              raw.end());
    return raw;
  }
  std::vector<CreatureNeighborView> out;
  const float radius_sq = radius * radius;
  ForEach(
      [&](const UCreature &creature)
      {
        if (creature.GetId() == skip_id || creature.IsPlayerCharacter())
        {
          return;
        }
        const glm::vec3 origin = creature.GetBodyOrigin();
        const glm::vec3 delta = origin - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          CreatureNeighborView neighbor;
          neighbor.Id = creature.GetId();
          neighbor.bodyOrigin = origin;
          out.push_back(neighbor);
        }
      });
  return out;
}

EnvironmentSample UCreatureRegistry::ProbeEnvironmentMemoized(
    const glm::vec3 &bodyOrigin, const glm::vec3 &sizeBlocks,
    const std::function<EnvironmentSample()> &compute) const
{
  const ProbeMemoKey key{QuantizeProbeCoord(bodyOrigin.x),
                         QuantizeProbeCoord(bodyOrigin.y),
                         QuantizeProbeCoord(bodyOrigin.z),
                         QuantizeProbeCoord(sizeBlocks.x),
                         QuantizeProbeCoord(sizeBlocks.y),
                         QuantizeProbeCoord(sizeBlocks.z),
                         CreatureGeneration};
  const auto now = std::chrono::steady_clock::now();
  if (const auto it = EnvironmentProbeMemo.find(key);
      it != EnvironmentProbeMemo.end())
  {
    if (std::chrono::duration<float>(now - it->second.Timestamp).count() <
        kProbeTtlSec)
    {
      return it->second.Sample;
    }
  }
  const EnvironmentSample sample = compute();
  if (EnvironmentProbeMemo.size() >= kProbeMemoMaxEntries)
  {
    EnvironmentProbeMemo.clear();
  }
  EnvironmentProbeMemo[key] = {sample, now};
  return sample;
}

void UCreatureRegistry::ClearEnvironmentProbeMemo() const
{
  EnvironmentProbeMemo.clear();
}

} // namespace cutum
