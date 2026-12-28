#include "App/FlightSim/FlightSimProbes.h"
#include "Core/Platform/Log.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Influence/InfluenceEvent.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Game/CreatureVisualQaPlacement.h"
#include "Game/CreatureVisualQaSpawner.h"
#include "Render/Camera/Camera.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <unordered_set>

namespace cutum
{
bool LoadFlightAssetGalleryPages(
    const FlightSimOptions &options,
    std::vector<std::vector<std::string>> &gallery_pages)
{
  if (!options.AssetGalleryManifest.empty())
  {
    std::ifstream manifest_stream(options.AssetGalleryManifest);
    if (!manifest_stream)
    {
      std::cerr << "flight-sim: could not read asset gallery manifest: "
                << options.AssetGalleryManifest << std::endl;
      return false;
    }
    try
    {
      const nlohmann::json manifest = nlohmann::json::parse(manifest_stream);
      std::map<int, std::vector<std::pair<int, std::string>>> indexed_pages;
      for (const auto &entry :
           manifest.value("blocks", nlohmann::json::array()))
      {
        if (!entry.is_object() || !entry.contains("name") ||
            !entry["name"].is_string())
        {
          continue;
        }
        const int page = entry.value("page", 0);
        const int slot = entry.value("slot", 0);
        if (page > 0)
        {
          indexed_pages[page].emplace_back(slot,
                                           entry["name"].get<std::string>());
        }
      }
      for (auto &[page_number, entries] : indexed_pages)
      {
        (void)page_number;
        std::sort(entries.begin(), entries.end());
        auto &page = gallery_pages.emplace_back();
        for (const auto &[slot, name] : entries)
        {
          (void)slot;
          page.push_back(name);
        }
      }
    }
    catch (const std::exception &error)
    {
      std::cerr << "flight-sim: invalid asset gallery manifest: "
                << error.what() << std::endl;
      return false;
    }
    if (gallery_pages.empty())
    {
      std::cerr << "flight-sim: asset gallery manifest contains no block pages"
                << std::endl;
      return false;
    }
  }
  return true;
}

void TickFlightCreatureGrid(const std::shared_ptr<UWorld> &world,
                            int ingame_frames_seen)
{
  if (std::getenv("CUBA_FLIGHT_QA_GRID") != nullptr && world)
  {
    world->SetTimeOfDayNormalized(0.35f);
    world->SetTimeFrozen(true);
  }
}

void TickFlightCreatureCloseReview(const std::shared_ptr<UWorld> &world,
                                   int ingame_frames_seen)
{
  if (ingame_frames_seen >= 30 &&
      std::getenv("CUBA_FLIGHT_QA_CLOSE") != nullptr)
  {
    if (auto camera = world->GetCurrentUserCamera())
    {
      world->ForEachCreature(
          [&](const UCreature &creature)
          {
            if (creature.GetSpawnSource() != CreatureSpawnSource::Qa ||
                creature.IsPlayerCharacter())
              return;
            const auto size = creature.GetCollisionSize();
            const float distance =
                std::max(.7f, std::max({size.x, size.y, size.z}) * 1.5f);
            const auto center =
                creature.GetBodyOrigin() + glm::vec3(0.f, size.y * .5f, 0.f);
            const bool waterClose =
                std::getenv("CUBA_FLIGHT_QA_WATER") != nullptr;
            auto offset =
                glm::vec3(.6f, waterClose ? .08f : .4f, -1.f) * distance;
            if (std::getenv("CUBA_FLIGHT_QA_LAVA") != nullptr)
            {
              const float yaw = glm::radians(creature.GetYaw());
              offset = glm::vec3(.6f * std::cos(yaw) + std::sin(yaw), .65f,
                                 -.6f * std::sin(yaw) + std::cos(yaw)) *
                       distance;
            }
            // Keep a review camera out of terrain; looking through a
            // shore bank is not evidence that the model rendered well.
            if (waterClose)
            {
              const auto &blocks = world->GetBlockWorld();
              auto &registry = world->GetBlockRegistry();
              for (int turn = 0; turn < 8; ++turn)
              {
                const float angle = glm::radians(45.f * turn);
                const auto candidate = glm::vec3(
                    offset.x * std::cos(angle) - offset.z * std::sin(angle),
                    offset.y,
                    offset.x * std::sin(angle) + offset.z * std::cos(angle));
                bool clear = true;
                for (int step = 1; step <= 32; ++step)
                {
                  const auto point =
                      center + candidate * (static_cast<float>(step) / 32.f);
                  // The collision/render grid is centred on integers.
                  // floor(point) can report water while the ray is
                  // already inside the neighbouring shore block.
                  const auto block = blocks.GetBlock(
                      glm::ivec3(glm::floor(point + glm::vec3(.5f))));
                  if (block != BLOCK_AIR && !registry.IsLiquid(block))
                  {
                    clear = false;
                    break;
                  }
                }
                if (clear)
                {
                  offset = candidate;
                  break;
                }
              }
            }
            const auto position = center + offset;
            const auto direction = center - position;
            camera->SetFreeMove(true);
            camera->SetPosition(position);
            camera->SetOrientation(
                glm::degrees(std::atan2(direction.z, direction.x)),
                glm::degrees(std::atan2(direction.y,
                                        std::hypot(direction.x, direction.z))));
          });
    }
  }
}

void TickFlightCreatureLifecycleProbes(const std::shared_ptr<UWorld> &world,
                                       int ingame_frames_seen,
                                       int qaBehaviorFrame,
                                       std::ofstream &qaBehaviorLog)
{
  // Kill QA (CUBA_FLIGHT_QA_KILL=1): at frame 300, inside a world
  // creature loop, each visited QA creature removes the next QA
  // creature and then itself (a kill plus a death in the same
  // visit). Logs what lookups and the map report during and
  // after the loop.
  if (qaBehaviorFrame == 300 && std::getenv("CUBA_FLIGHT_QA_KILL") != nullptr)
  {
    std::vector<CreatureId> qaIds;
    world->ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.GetSpawnSource() == CreatureSpawnSource::Qa)
          {
            qaIds.push_back(c.GetId());
          }
        });
    int visited = 0;
    int stillAliveInLoop = 0;
    int lookupsHidden = 0;
    world->ForEachCreature(
        [&](UCreature &c)
        {
          if (c.GetSpawnSource() != CreatureSpawnSource::Qa)
          {
            return;
          }
          ++visited;
          const auto it = std::find(qaIds.begin(), qaIds.end(), c.GetId());
          const CreatureId victim =
              qaIds[(static_cast<size_t>(it - qaIds.begin()) + 1) %
                    qaIds.size()];
          world->RemoveCreature(victim);
          lookupsHidden += world->GetCreature(victim) == nullptr;
          world->RemoveCreature(c.GetId());
          // The visited body must still be intact here.
          stillAliveInLoop +=
              c.GetId() != 0 && c.GetBounds().profile.restSizeBlocks.y > 0.0f;
        });
    int remaining = 0;
    world->ForEachCreature(
        [&](const UCreature &c)
        { remaining += c.GetSpawnSource() == CreatureSpawnSource::Qa; });
    qaBehaviorLog << "kill qa=" << qaIds.size() << " visited=" << visited
                  << " aliveInLoop=" << stillAliveInLoop
                  << " lookupsHidden=" << lookupsHidden
                  << " remainingAfter=" << remaining << std::endl;
    if (auto camera = world->GetCurrentUserCamera())
    {
      glm::vec3 pos = camera->GetPosition();
      pos.x += 4.0f;
      qaBehaviorLog << "respawn id="
                    << world->SpawnCreature("pig", pos, "",
                                            CreatureSpawnSource::Qa)
                    << std::endl;
    }
  }
  // View-spawn QA (CUBA_FLIGHT_QA_VIEWSPAWN=ogre,whale,...): try
  // the creative "spawn by view" for each species facing four
  // directions, log the outcome (or the blocked hint) and the
  // distance from the player, then remove the spawned creature.
  if (const char *qaViewSpawn = std::getenv("CUBA_FLIGHT_QA_VIEWSPAWN");
      qaViewSpawn != nullptr && qaBehaviorFrame == 90 &&
      ingame_frames_seen >= 60)
  {
    if (auto camera = world->GetCurrentUserCamera())
    {
      std::string list(qaViewSpawn);
      size_t start = 0;
      while (start <= list.size())
      {
        const size_t comma = list.find(',', start);
        const std::string species =
            list.substr(start, comma == std::string::npos ? std::string::npos
                                                          : comma - start);
        start = comma == std::string::npos ? list.size() + 1 : comma + 1;
        if (species.empty())
        {
          continue;
        }
        for (const float yaw : {0.0f, 90.0f, 180.0f, 270.0f})
        {
          camera->SetOrientation(yaw, -30.0f);
          CreatureId maxId = 0;
          world->ForEachCreature([&](const UCreature &c)
                                 { maxId = std::max(maxId, c.GetId()); });
          const bool ok = world->SpawnCreatureByView(species);
          qaBehaviorLog << "viewspawn " << species << " yaw=" << yaw
                        << " ok=" << ok;
          CreatureId newId = 0;
          world->ForEachCreature(
              [&](const UCreature &c)
              {
                if (c.GetId() > maxId)
                {
                  newId = c.GetId();
                }
              });
          if (const UCreature *spawned = world->GetCreature(newId))
          {
            const glm::vec3 p = spawned->GetBodyOrigin();
            const glm::vec3 cp = camera->GetPosition();
            qaBehaviorLog << " pos=" << p.x << "," << p.y << "," << p.z
                          << " distXZ=" << std::hypot(p.x - cp.x, p.z - cp.z)
                          << " inBlock="
                          << world->CheckBlockCollisionVolume(
                                 spawned->GetCollisionVolume());
            world->RemoveCreature(newId);
          }
          else
          {
            qaBehaviorLog << " hint="
                          << world->GetCreatureSpawnBlockedHint(species);
          }
          qaBehaviorLog << std::endl;
        }
      }
    }
  }
  // Melee QA (CUBA_FLIGHT_QA_MELEE=1): log every attack event of
  // a QA creature with its outcome and whether the straight ray
  // from the attacker's eye to the target's center crosses blocks.
  if (qaBehaviorFrame == 1 && std::getenv("CUBA_FLIGHT_QA_MELEE") != nullptr)
  {
    struct QaMeleeSink final : IUInfluenceEventSink
    {
      UWorld *World{nullptr};
      std::ofstream *Log{nullptr};
      void OnInfluenceEvent(const InfluenceEvent &ev) override
      {
        if (ev.Channel != InfluenceChannel::Melee ||
            ev.Kind == InfluenceEventKind::DigProgress)
        {
          return;
        }
        const UCreature *src = World->GetCreature(ev.SourceId);
        if (!src || src->GetSpawnSource() != CreatureSpawnSource::Qa)
        {
          return;
        }
        *Log << "melee src=" << src->GetTypeId() << "#" << ev.SourceId
             << " kind="
             << (ev.Kind == InfluenceEventKind::Applied ? "applied"
                                                        : "cancelled")
             << " reason=" << ev.CancelReason;
        const CreatureId tid = ev.TargetIds.empty()
                                   ? World->GetControlledCreatureId()
                                   : ev.TargetIds.front();
        if (const UCreature *tgt = World->GetCreature(tid))
        {
          const glm::vec3 eye = src->GetEyePosition();
          const glm::vec3 center =
              tgt->GetBodyOrigin() +
              glm::vec3(0.0f, 0.5f * tgt->GetBounds().profile.restSizeBlocks.y,
                        0.0f);
          const glm::vec3 d = center - eye;
          const bool blocked = glm::length(d) > 1e-4f &&
                               RaycastSolidBlocks(World->GetBlockWorld(),
                                                  World->GetBlockRegistry(),
                                                  eye, d, glm::length(d))
                                   .has_value();
          *Log << " tgt=" << tid << " centerRayBlocked=" << blocked;
        }
        *Log << std::endl;
      }
    };
    static QaMeleeSink qaMeleeSink;
    qaMeleeSink.World = world.get();
    qaMeleeSink.Log = &qaBehaviorLog;
    InfluenceEvents::AddSink(&qaMeleeSink);
  }
}

/// Motion of the QA creatures on a wall clock (four times a second) and how
/// many frames ran creature brains. The per-30-frames lines below carry no
/// time, so a body that hangs could not be told from a slow frame rate.
void RecordFlightCreatureMotion(const UWorld &world, bool spawned,
                                std::ostream &log)
{
  using clock_t = std::chrono::steady_clock;
  static clock_t::time_point start{};
  static double nextSampleSec = 0.0;
  static int frames = 0;
  static int brainFrames = 0;
  static int brainsTicked = 0;
  static double creatureMs = 0.0;
  static double brainMs = 0.0;
  static double brainMsMax = 0.0;
  if (!spawned)
  {
    return;
  }
  const auto now = clock_t::now();
  if (start == clock_t::time_point{})
  {
    start = now;
  }
  const PhysicsTelemetry &telemetry = world.GetPhysicsTelemetry();
  ++frames;
  brainFrames += telemetry.CreaturesAiBudget > 0 ? 1 : 0;
  brainsTicked += telemetry.CreaturesAiBudget;
  creatureMs += telemetry.CreatureTickMs;
  brainMs += telemetry.EnvironmentTickMs;
  brainMsMax = std::max(brainMsMax, telemetry.EnvironmentTickMs);
  const double t = std::chrono::duration<double>(now - start).count();
  // What a plant eaten or grown back costs: the frame of the edit and the
  // longest of the ten after it.
  {
    static std::size_t edits = 0;
    static int framesAfter = -1;
    static double editMs = 0.0;
    static double maxMs = 0.0;
    const UForageService &forage = world.GetCreatureEcology().GetForage();
    const double frameMs = world.GetWallFrameDelta() * 1000.0;
    if (framesAfter >= 0)
    {
      // This frame's delta is the length of the frame before.
      (framesAfter == 0 ? editMs : maxMs) =
          framesAfter == 0 ? frameMs : std::max(maxMs, frameMs);
      if (++framesAfter > 10)
      {
        log << "edit t=" << t << " frame=" << editMs << " next10=" << maxMs
            << '\n';
        framesAfter = -1;
      }
    }
    if (const std::size_t n = forage.EatenCount() + forage.RegrownCount();
        n != edits)
    {
      edits = n;
      framesAfter = 0;
      editMs = maxMs = 0.0;
    }
  }
  if (t < nextSampleSec)
  {
    return;
  }
  nextSampleSec = t + 0.25;
  log << "clock t=" << t << " frames=" << frames
      << " brainFrames=" << brainFrames << " brains=" << brainsTicked
      << " creatures=" << telemetry.CreaturesTotal
      << " creatureMs=" << creatureMs << " brainMs=" << brainMs
      << " brainMsMax=" << brainMsMax
      << " groups=" << world.GetCreatureGroups().GroupCount()
      << " companions=" << world.GetCreatureGroups().CompanionCount();
  int hunting = 0;
  world.ForEachCreature([&](const UCreature &creature)
                        { hunting += creature.GetIntent().hunting ? 1 : 0; });
  const UCreatureEcology &ecology = world.GetCreatureEcology();
  log << " hunting=" << hunting
      << " eaten=" << ecology.GetForage().EatenCount()
      << " regrown=" << ecology.GetForage().RegrownCount()
      << " kills=" << ecology.KillsByHunters()
      << " born=" << world.GetCreatureBonds().BornCount();
  if (const UCreature *player = world.GetControlledCreature())
  {
    const glm::vec3 p = player->GetBodyOrigin();
    log << " px=" << p.x << " py=" << p.y << " pz=" << p.z;
  }
  log << '\n';
  world.ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter())
        {
          return;
        }
        const glm::vec3 p = creature.GetBodyOrigin();
        log << "m t=" << t << ' ' << creature.GetTypeId() << '#'
            << creature.GetId() << ' ' << p.x << ' ' << p.y << ' ' << p.z
            << " state="
            << static_cast<int>(creature.GetLocomotionFacts().state)
            << " wish=" << creature.GetIntent().moveSpeed << '\n';
        const CreatureVitals &vitals = creature.GetVitals();
        log << "e t=" << t << ' ' << creature.GetTypeId() << '#'
            << creature.GetId() << " food="
            << vitals.satiety / std::max(1.f, vitals.maxSatiety)
            << " health=" << vitals.health
            << " hunting=" << creature.GetIntent().hunting
            << " trust=" << creature.GetBond().trust
            << " tame=" << creature.GetBond().tame
            << " grow=" << creature.GetBond().growSec
            << " size=" << creature.GetCollisionSize().y << '\n';
      });
}

/// CUBA_FLIGHT_QA_EXPOSE=1: stone rooms beside the camera, each with one
/// creature put into the wrong (or right) element. The outcome of every room
/// goes to qa_behavior.txt as "expose ..." lines.
void TickFlightExposureProbe(UWorld &world, int frame, std::ostream &log)
{
  struct Room
  {
    const char *species;
    /// 'l' dry land, 'w' water under a lid, 'p' open pool level with its rim,
    /// 'n' dry land beside a pool, 'v' lava.
    char kind;
    CreatureId id;
    bool gone;
  };
  static Room rooms[] = {{"trout", 'l', 0, false},  {"trout", 'n', 0, false},
                         {"cow", 'w', 0, false},    {"cow", 'p', 0, false},
                         {"owl", 'w', 0, false},    {"cow", 'v', 0, false},
                         {"lobster", 'l', 0, false}, {"trout", 'w', 0, false},
                         {"dolphin", 'l', 0, false}, {"fire_spirit", 'v', 0, false}};
  static glm::ivec3 origin(0);
  static std::chrono::steady_clock::time_point start;
  constexpr int kRooms = static_cast<int>(sizeof(rooms) / sizeof(rooms[0]));
  constexpr int kPitch = 11;
  if (std::getenv("CUBA_FLIGHT_QA_EXPOSE") == nullptr || frame < 61)
  {
    return;
  }
  const auto corner = [&](int n)
  { return origin + glm::ivec3((n % 5) * kPitch, 0, (n / 5) * kPitch); };
  const int step = frame - 61;
  if (step == 0)
  {
    const auto camera = world.GetCurrentUserCamera();
    if (!camera)
    {
      throw std::runtime_error("Exposure QA requires a camera");
    }
    // Keep the rooms clear of the terrain underneath the camera.
    origin = WorldPosToBlock(camera->GetPosition()) + glm::ivec3(6, 4, -10);
    start = std::chrono::steady_clock::now();
  }
  if (step <= kRooms)
  {
    // Build an empty nursery separate from the test subjects. Its dry half
    // supports the entire cow footprint and its pool stays free for swimmers.
    const Room nursery = {"", 'p', 0, false};
    const Room &room = step == kRooms ? nursery : rooms[step];
    const glm::ivec3 c = corner(step);
    const bool pool = room.kind == 'p' || room.kind == 'n';
    for (int x = 0; x < 9; ++x)
      for (int z = 0; z < 9; ++z)
        for (int y = 0; y < 4; ++y)
        {
          const bool inner = x >= 2 && x <= 6 && z >= 2 && z <= 6;
          const bool basin = pool ? inner && x >= 4 : inner;
          const char *block = "air";
          if (y == 0 || (y < 3 && !basin && (pool || !inner)))
            block = "stone";
          else if (y == 3 && (room.kind == 'w' || room.kind == 'l') )
            block = "stone";
          else if (y < 3 && basin && (room.kind == 'w' || pool))
            block = "water";
          else if (y == 1 && basin && room.kind == 'v')
            block = "lava";
          if (!world.ReplaceBlockAt(c + glm::ivec3(x, y, z), block))
          {
            throw std::runtime_error("Exposure QA failed to place " +
                                     std::string(block) + " in room " +
                                     std::to_string(step));
          }
        }
    return;
  }
  // Ten frames apart: the nursery must be seen as empty again.
  constexpr int kFirstSpawn = kRooms + 20, kSpawnGap = 10;
  if (step >= kFirstSpawn && step < kFirstSpawn + kRooms * kSpawnGap &&
      (step - kFirstSpawn) % kSpawnGap == 0)
  {
    const auto def = [&](const Room &room)
    { return world.GetCreatureDefinition(room.species); };
    const int n = (step - kFirstSpawn) / kSpawnGap;
    {
      Room &room = rooms[n];
      // Spawning checks the habitat, so spawn where it is right and move.
      const bool aquatic = def(room) && def(room)->habitat == CreatureHabitat::Aquatic;
      const bool aerial = def(room) && def(room)->habitat == CreatureHabitat::Aerial;
      const glm::vec3 nursery =
          aquatic ? glm::vec3(corner(kRooms) + glm::ivec3(5, 2, 4))
                  : glm::vec3(corner(kRooms) + glm::ivec3(2, aerial ? 6 : 3, 4)) -
                        glm::vec3(0.f, 0.5f, 0.f);
      room.id = world.SpawnCreature(room.species, nursery, "",
                                    CreatureSpawnSource::Qa);
      UCreature *creature = world.GetCreature(room.id);
      log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
          << " id=" << room.id << '\n';
      if (!room.id || !creature)
      {
        log.flush();
        throw std::runtime_error("Exposure QA failed to spawn " +
                                 std::string(room.species) + " in room " +
                                 std::to_string(n));
      }
      const bool top = room.kind == 'p' || room.kind == 'n';
      const glm::ivec3 cell = room.kind == 'n' ? glm::ivec3(2, 3, 4)
                              : top            ? glm::ivec3(5, 2, 4)
                                               : glm::ivec3(4, 1, 4);
      creature->SetBodyOrigin(glm::vec3(corner(n) + cell) -
                              glm::vec3(0.f, 0.49f, 0.f));
      creature->GetLocomotion().Reset();
    }
    start = std::chrono::steady_clock::now();
  }
  if (step < kFirstSpawn + 1 || step % 15 != 0)
  {
    return;
  }
  const double t = std::chrono::duration<double>(
                       std::chrono::steady_clock::now() - start)
                       .count();
  for (int n = 0; n < kRooms; ++n)
  {
    Room &room = rooms[n];
    if (room.id == 0 || room.gone)
    {
      continue;
    }
    const UCreature *creature = world.GetCreature(room.id);
    if (!creature)
    {
      room.gone = true;
      log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
          << " DIED t=" << t << '\n';
      continue;
    }
    const glm::vec3 p = creature->GetBodyOrigin() - glm::vec3(corner(n));
    const CreatureSurroundings at = world.SampleSurroundings(
        creature->GetBodyOrigin(), creature->GetCollisionSize());
    log << "expose room=" << n << ' ' << room.species << ' ' << room.kind
        << " t=" << t << " breath=" << creature->GetVitals().breath
        << " hp=" << creature->GetVitals().health << " at=" << p.x << ','
        << p.y << ',' << p.z << " water=" << at.inWater
        << " head=" << at.headInWater << " lava=" << at.inLava
        << " ground=" << at.onGround << '\n';
  }
}

/// Bond QA. CUBA_FLIGHT_QA_HOLD=<item>: keeps it in the player's hand.
/// CUBA_FLIGHT_QA_FEED=<sec>: from that time on uses it, twice a second, on
/// every animal within six blocks that takes it.
/// CUBA_FLIGHT_QA_PET_ORDER=<sec>: tells the pets to wait at that time and to
/// follow ten seconds later. CUBA_FLIGHT_QA_GROW=<sec>: the young grow up in
/// that time. CUBA_FLIGHT_QA_WALK=<blocks/s>: from the eighth to
/// the 28th second the player goes along +X with the eyes above the ground.
void TickFlightBondProbe(UWorld &world, std::ostream &log)
{
  static const auto since = std::chrono::steady_clock::now();
  const float t =
      std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
          .count();
  UCreature *player = world.GetControlledCreature();
  if (!player)
  {
    return;
  }
  static float before = t;
  const float dt = t - std::exchange(before, t);
  const auto camera = world.GetCurrentUserCamera();
  if (const char *walk = std::getenv("CUBA_FLIGHT_QA_WALK");
      walk && camera && t >= 8.f && t < 28.f)
  {
    glm::vec3 eye = camera->GetPosition();
    eye.x += std::strtof(walk, nullptr) * dt;
    const auto feet = world.QueryGroundFeetYColumn(
        WorldCoordToBlockIndex(eye.x), WorldCoordToBlockIndex(eye.z));
    eye.y = feet ? *feet + player->GetEyeOffset().y : eye.y;
    camera->SetPosition(eye);
  }
  UCreatureInventory &inventory = player->GetInventory();
  if (const char *hold = std::getenv("CUBA_FLIGHT_QA_HOLD"))
  {
    const InventoryEntryRef *active = inventory.GetActiveEntryRef();
    if (!active || active->Id != hold)
    {
      InventoryEntryRef item;
      item.empty = false;
      item.kind = InventoryEntryKind::Item;
      item.Id = hold;
      item.count = 1; // Creative does not use it up
      inventory.AssignToHotbar(inventory.GetActiveBarIndex(),
                               inventory.GetActiveSlotIndex(), item);
    }
  }
  const auto use = [&](const char *what, float reach, bool orders)
  {
    std::vector<CreatureId> targets;
    world.ForEachCreature(
        [&](const UCreature &creature)
        {
          const auto offer =
              world.GetCreatureBonds().WhatUseDoes(world, *player, creature);
          if (offer != UCreatureBonds::Offer::None &&
              (offer != UCreatureBonds::Offer::Feed) == orders &&
              glm::distance(creature.GetBodyOrigin(),
                            player->GetBodyOrigin()) <= reach)
          {
            targets.push_back(creature.GetId());
          }
        });
    for (const CreatureId id : targets)
    {
      UCreature &target = *world.GetCreature(id);
      const std::string answer =
          world.GetCreatureBonds().Use(world, *player, target);
      log << "bond t=" << t << ' ' << what << ' ' << target.GetTypeId() << '#'
          << id << " trust=" << target.GetBond().trust << " \"" << answer
          << "\"" << std::endl;
    }
  };
  static float nextFeed = 0.f;
  if (const char *feed = std::getenv("CUBA_FLIGHT_QA_FEED");
      feed && t >= std::strtof(feed, nullptr) && t >= nextFeed)
  {
    nextFeed = t + 0.5f;
    use("feed", 6.f, false);
  }
  static int orders = 0;
  if (const char *order = std::getenv("CUBA_FLIGHT_QA_PET_ORDER");
      order && orders < 2 &&
      t >= std::strtof(order, nullptr) + 10.f * static_cast<float>(orders))
  {
    ++orders;
    use("order", 200.f, true);
  }
  if (const char *grow = std::getenv("CUBA_FLIGHT_QA_GROW"))
  {
    const float seconds = std::strtof(grow, nullptr);
    if (seconds <= 0.f || !std::isfinite(seconds))
    {
      throw std::runtime_error("CUBA_FLIGHT_QA_GROW requires positive seconds");
    }
    world.ForEachCreature(
        [&](UCreature &creature)
        {
          UCreatureBonds::AdvanceGrowth(world, creature,
                                        dt * BondRules::kGrowSec / seconds);
        });
  }
}

void TickFlightCreatureBehavior(const std::shared_ptr<UWorld> &world,
                                int ingame_frames_seen)
{
  if (const char *qaBehavior = std::getenv("CUBA_FLIGHT_QA_BEHAVIOR");
      qaBehavior != nullptr && world)
  {
    static bool qaBehaviorSpawned = false;
    static int qaBehaviorFrame = 0;
    static std::ofstream qaBehaviorLog("qa_behavior.txt");
    ++qaBehaviorFrame;
    RecordFlightCreatureMotion(*world, qaBehaviorSpawned, qaBehaviorLog);
    TickFlightExposureProbe(*world, qaBehaviorSpawned ? ingame_frames_seen : 0,
                            qaBehaviorLog);
    TickFlightCreatureLifecycleProbes(world, ingame_frames_seen,
                                      qaBehaviorFrame, qaBehaviorLog);
    if (qaBehaviorSpawned)
    {
      TickFlightBondProbe(*world, qaBehaviorLog);
    }
    // Save QA (CUBA_FLIGHT_QA_SAVE_AT=<sec>): write creatures.json of the
    // running world the way the game does; a later run loads it.
    if (const char *saveAt = std::getenv("CUBA_FLIGHT_QA_SAVE_AT");
        saveAt != nullptr && qaBehaviorSpawned)
    {
      static const auto since = std::chrono::steady_clock::now();
      static bool saved = false;
      if (!saved &&
          std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
                  .count() >= std::strtof(saveAt, nullptr))
      {
        saved = true;
        world->SaveCreatures(world->GetWorldFolderPath() + "/creatures.json");
        qaBehaviorLog << "saved groups="
                      << world->GetCreatureGroups().GroupCount()
                      << " companions="
                      << world->GetCreatureGroups().CompanionCount()
                      << std::endl;
      }
    }
    // Fright QA (CUBA_FLIGHT_QA_SCARE=<sec>): one point of damage from the
    // player to the first QA creature; its group should run with it.
    if (const char *scare = std::getenv("CUBA_FLIGHT_QA_SCARE");
        scare != nullptr && qaBehaviorSpawned)
    {
      static const auto since = std::chrono::steady_clock::now();
      static bool scared = false;
      if (!scared &&
          std::chrono::duration<float>(std::chrono::steady_clock::now() - since)
                  .count() >= std::strtof(scare, nullptr))
      {
        scared = true;
        CreatureId first = 0;
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                  (first == 0 || creature.GetId() < first))
              {
                first = creature.GetId();
              }
            });
        if (UCreature *creature = world->GetCreature(first))
        {
          CreatureVitalsSystem::ApplyDamage(*world, *creature, 1.0f,
                                            world->GetGameMode(), "qa",
                                            world->GetControlledCreatureId());
          qaBehaviorLog << "scare " << creature->GetTypeId() << '#' << first
                        << std::endl;
        }
      }
    }
    // Survival allows no hand-made creatures: log what the save brought.
    if (!qaBehaviorSpawned && ingame_frames_seen >= 60 &&
        !ModePolicy::AllowsQaSpawner(world->GetGameMode()))
    {
      qaBehaviorSpawned = true;
    }
    if (!qaBehaviorSpawned && ingame_frames_seen >= 60 &&
        ModePolicy::AllowsQaSpawner(world->GetGameMode()))
    {
      if (auto camera = world->GetCurrentUserCamera())
      {
        qaBehaviorSpawned = true;
        // Face the spawn group (+X) so captures show the mobs.
        camera->SetOrientation(0.0f, -30.0f);
        std::string list(qaBehavior);
        size_t start = 0;
        int slot = 0;
        while (start <= list.size())
        {
          const size_t comma = list.find(',', start);
          const std::string species =
              list.substr(start, comma == std::string::npos ? std::string::npos
                                                            : comma - start);
          start = comma == std::string::npos ? list.size() + 1 : comma + 1;
          if (species.empty())
          {
            continue;
          }
          glm::vec3 pos = camera->GetPosition();
          pos.x += 4.0f + 1.5f * static_cast<float>(slot % 4);
          pos.z += 2.0f * static_cast<float>(slot / 4) - 1.0f;
          ++slot;
          const CreatureId id =
              world->SpawnCreature(species, pos, "", CreatureSpawnSource::Qa);
          // CUBA_FLIGHT_QA_TAME=1: those that can be pets are.
          const CreatureDefinition *kind = world->GetCreatureDefinition(species);
          if (UCreature *pet = world->GetCreature(id);
              pet && kind && kind->ecology.tameable &&
              std::getenv("CUBA_FLIGHT_QA_TAME") != nullptr)
          {
            UCreatureBonds::MakePet(*world, *pet);
          }
          qaBehaviorLog << "spawn " << species << " id=" << id << std::endl;
        }
      }
    }
    // Ride QA (CUBA_FLIGHT_QA_RIDE=1): drop the player onto the
    // first QA creature from 8 blocks and log rider vs back height.
    if (qaBehaviorSpawned && std::getenv("CUBA_FLIGHT_QA_RIDE") != nullptr)
    {
      static CreatureId rideId = 0;
      if (qaBehaviorFrame >= 60 && rideId == 0)
      {
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              // CUBA_FLIGHT_QA_RIDE_SPECIES picks the mount by
              // species (default: first QA creature).
              const char *rideSpecies =
                  std::getenv("CUBA_FLIGHT_QA_RIDE_SPECIES");
              if (rideId == 0 &&
                  creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                  (rideSpecies == nullptr ||
                   creature.GetTypeId() == rideSpecies))
              {
                rideId = creature.GetId();
              }
            });
      }
      if (qaBehaviorFrame == 90)
      {
        if (UCreature *target = world->GetCreature(rideId))
        {
          if (auto camera = world->GetCurrentUserCamera())
          {
            const glm::vec3 p = target->GetBodyOrigin();
            const float top = p.y + target->GetCollisionSize().y;
            camera->SetFreeMove(false);
            const char *dropEnv = std::getenv("CUBA_FLIGHT_QA_RIDE");
            const float drop = std::max(0.3f, std::strtof(dropEnv, nullptr));
            camera->SetPosition(glm::vec3(p.x, top + drop + 1.6f, p.z));
            camera->ResetVerticalPhysics();
          }
        }
      }
      // Hold the mount still while the rider lands (frames 60-170);
      // afterwards it wanders so carrying can be observed.
      if (rideId != 0 && qaBehaviorFrame >= 60 && qaBehaviorFrame < 170)
      {
        if (UCreature *target = world->GetCreature(rideId))
        {
          target->ClearIntent();
        }
      }
      if (rideId != 0 && qaBehaviorFrame >= 90 && qaBehaviorFrame < 900)
      {
        const UCreature *target = world->GetCreature(rideId);
        const UCreature *rider = world->GetControlledCreature();
        if (target && rider)
        {
          const glm::vec3 t = target->GetBodyOrigin();
          const glm::vec3 r = rider->GetBodyOrigin();
          qaBehaviorLog << "ride f=" << qaBehaviorFrame << " rider=" << r.x
                        << "," << r.y << "," << r.z
                        << " mobTop=" << t.y + target->GetCollisionSize().y
                        << " mob=" << t.x << "," << t.z
                        << " dxz=" << std::hypot(r.x - t.x, r.z - t.z);
          const CollisionVolume rv = rider->GetCollisionVolume();
          const auto mount =
              world->FindMountCreatureUnder(r, rv.halfExtents, rider->GetId());
          qaBehaviorLog << " mountFound=" << (mount ? 1 : 0) << " riderInBlock="
                        << world->CheckBlockCollisionVolume(rv);
          if (mount)
          {
            qaBehaviorLog << " backY=" << mount->second;
          }
          const CollisionVolume tv = target->GetCollisionVolume();
          qaBehaviorLog << " volTop=" << tv.center.y + tv.halfExtents.y
                        << " vy="
                        << rider->GetLocomotion().GetVerticalVelocity()
                        << " onGround=" << rider->GetLocomotion().IsOnGround()
                        << " feetY=" << rider->GetLocomotion().GetFeetY()
                        << " anch=" << rider->GetLocomotion().IsFeetAnchored();
          if (auto cam = world->GetCurrentUserCamera())
          {
            qaBehaviorLog << " camY=" << cam->GetPosition().y
                          << " stance=" << cam->GetStanceBlend() << " mountId="
                          << cam->GetLocomotionController().GetMountSupportId();
          }
          qaBehaviorLog << std::endl;
        }
      }
    }
    // Follow-cam on the first QA creature (CUBA_FLIGHT_QA_FOLLOW=1)
    // so captures show limb motion at readable size.
    if (const char *follow = std::getenv("CUBA_FLIGHT_QA_FOLLOW");
        qaBehaviorSpawned && follow != nullptr)
    {
      if (auto camera = world->GetCurrentUserCamera())
      {
        static CreatureId followId = 0;
        // CUBA_FLIGHT_QA_FOLLOW_SITTING=1: rests are random, so go to whichever
        // flyer sits right now and stay until it leaves.
        const UCreature *followed = world->GetCreature(followId);
        if (std::getenv("CUBA_FLIGHT_QA_FOLLOW_SITTING") != nullptr &&
            !(followed && followed->GetIntent().land))
        {
          world->ForEachCreature(
              [&](const UCreature &creature)
              {
                if (creature.GetSpawnSource() == CreatureSpawnSource::Qa &&
                    creature.GetIntent().land &&
                    creature.GetLocomotionFacts().onGround)
                {
                  followId = creature.GetId();
                }
              });
        }
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
              {
                return;
              }
              if (followId == 0)
              {
                followId = creature.GetId();
              }
              if (creature.GetId() != followId)
              {
                return;
              }
              const glm::vec3 p = creature.GetBodyOrigin();
              camera->SetFreeMove(true);
              // CUBA_FLIGHT_QA_FOLLOW above 1 is the distance in blocks: a
              // bird does not sit down with the player next to it.
              const float back = std::max(3.0f, std::strtof(follow, nullptr));
              camera->SetPosition(p + glm::vec3(-back, 1.4f, 0.0f));
              camera->SetOrientation(0.0f, back > 3.0f ? 0.0f : -8.0f);
            });
      }
    }
    // Pick QA (CUBA_FLIGHT_QA_PICK=1): aim at each QA creature from
    // the player's eye and log what the view pick returns (it used
    // to return the viewer itself).
    if (qaBehaviorSpawned && qaBehaviorFrame % 30 == 15 &&
        std::getenv("CUBA_FLIGHT_QA_PICK") != nullptr)
    {
      if (auto cam = world->GetCurrentUserCamera())
      {
        const glm::vec3 eye = cam->GetPosition();
        world->ForEachCreature(
            [&](const UCreature &creature)
            {
              if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
              {
                return;
              }
              const glm::vec3 size =
                  creature.GetBounds().profile.restSizeBlocks;
              const glm::vec3 aim = creature.GetBodyOrigin() +
                                    glm::vec3(0.0f, size.y * 0.5f, 0.0f) - eye;
              const auto picked = world->PickCreatureByView(eye, aim, 64.0f);
              qaBehaviorLog << "pick f=" << qaBehaviorFrame
                            << " target=" << creature.GetTypeId() << "#"
                            << creature.GetId()
                            << " got=" << (picked ? *picked : 0)
                            << " self=" << world->GetControlledCreatureId()
                            << " dist=" << glm::length(aim) << std::endl;
            });
      }
    }
    if (qaBehaviorSpawned && qaBehaviorFrame % 30 == 0)
    {
      world->ForEachCreature(
          [&](const UCreature &creature)
          {
            if (creature.GetSpawnSource() != CreatureSpawnSource::Qa)
            {
              return;
            }
            const glm::vec3 p = creature.GetBodyOrigin();
            const CreatureLocomotionFacts &f = creature.GetLocomotionFacts();
            qaBehaviorLog << "f=" << qaBehaviorFrame << " "
                          << creature.GetTypeId() << "#" << creature.GetId()
                          << " pos=" << p.x << "," << p.y << "," << p.z
                          << " state=" << static_cast<int>(f.state)
                          << " speed=" << f.horizontalSpeed
                          << " phase=" << f.animPhase
                          << " ground=" << f.onGround
                          << " yaw=" << creature.GetYaw() << " box="
                          << creature.GetBounds().profile.restSizeBlocks.x
                          << "x"
                          << creature.GetBounds().profile.restSizeBlocks.z;
            if (auto cam = world->GetCurrentUserCamera())
            {
              const glm::vec3 cp = cam->GetPosition();
              qaBehaviorLog << " cam=" << cp.x << "," << cp.y << "," << cp.z;
            }
            qaBehaviorLog << " blockBelow="
                          << static_cast<int>(
                                 world->GetBlockWorld().GetBlock(glm::ivec3(
                                     static_cast<int>(std::floor(p.x)),
                                     static_cast<int>(std::floor(p.y)) - 1,
                                     static_cast<int>(std::floor(p.z)))))
                          << std::endl;
          });
    }
  }
}

bool PlaceFlightWaterProbe(const std::shared_ptr<UWorld> &world, glm::vec3 &pos)
{
  bool placed_underwater = false;
  if (const char *find_water = std::getenv("CUBA_FLIGHT_FIND_WATER");
      find_water && find_water[0] == '1')
  {
    const UBlockWorld &bw = world->GetBlockWorld();
    UBlockRegistry &reg = world->GetBlockRegistry();
    const int sea_i = world->GetProceduralSettings().SeaLevel;
    const int origin_x = static_cast<int>(std::floor(pos.x));
    const int origin_z = static_cast<int>(std::floor(pos.z));
    float depth_under = 2.5f;
    if (const char *du = std::getenv("CUBA_FLIGHT_WATER_UNDER"))
    {
      depth_under = std::strtof(du, nullptr);
    }
    int best_d2 = 1 << 30;
    glm::ivec3 best(0);
    for (int dz = -64; dz <= 64; dz += 3)
    {
      for (int dx = -64; dx <= 64; dx += 3)
      {
        const int x = origin_x + dx;
        const int z = origin_z + dz;
        int top = -1;
        for (int y = sea_i + 2; y >= sea_i - 40; --y)
        {
          const BlockId id = bw.GetBlock(glm::ivec3(x, y, z));
          if (id == BLOCK_AIR)
          {
            continue;
          }
          if (reg.IsLiquid(id))
          {
            top = y;
          }
          break;
        }
        if (top < 0)
        {
          continue;
        }
        int depth = 0;
        for (int y = top; y > top - 12; --y)
        {
          if (!reg.IsLiquid(bw.GetBlock(glm::ivec3(x, y, z))))
          {
            break;
          }
          ++depth;
        }
        const int d2 = dx * dx + dz * dz;
        if (depth >= 6 && d2 < best_d2)
        {
          best_d2 = d2;
          best = glm::ivec3(x, top, z);
        }
      }
    }
    if (best_d2 < (1 << 30))
    {
      pos =
          glm::vec3(best.x + 0.5f, static_cast<float>(best.y + 1) - depth_under,
                    best.z + 0.5f);
      placed_underwater = true;
      std::cout << "flight-sim: underwater probe at " << best.x << "," << best.y
                << "," << best.z << std::endl;
    }
    else
    {
      std::cout << "flight-sim: underwater probe found no water" << std::endl;
    }
  }
  return placed_underwater;
}


UFlightAssetGallery::UFlightAssetGallery(
    std::shared_ptr<UWorld> world_,
    const std::vector<std::vector<std::string>> &pages)
    : world(std::move(world_)), gallery_pages(pages)
{
}

void UFlightAssetGallery::InstallPage(int page_index)
{
  if (page_index < 0 || page_index >= static_cast<int>(gallery_pages.size()))
  {
    return;
  }
  UBlockWorld &block_world = world->GetBlockWorld();
  UBlockRegistry &registry = world->GetBlockRegistry();
  std::vector<glm::ivec3> changed;
  changed.reserve(asset_gallery_sample_positions.size() +
                  gallery_pages[page_index].size());
  for (const glm::ivec3 &pos : asset_gallery_sample_positions)
  {
    block_world.SetBlock(pos, BLOCK_AIR);
    changed.push_back(pos);
  }
  asset_gallery_sample_positions.clear();
  const auto &names = gallery_pages[page_index];
  for (size_t slot = 0;
       slot < static_cast<size_t>(kAssetGalleryCols * kAssetGalleryRows);
       ++slot)
  {
    const int x =
        asset_gallery_start_x +
        static_cast<int>(slot % kAssetGalleryCols) * kAssetGallerySpacing;
    const int z =
        asset_gallery_start_z +
        static_cast<int>(slot / kAssetGalleryCols) * kAssetGallerySpacing;
    const glm::ivec3 pos(x, asset_gallery_floor_y + 1, z);
    if (slot >= names.size())
    {
      block_world.SetBlock(pos, BLOCK_AIR);
      changed.push_back(pos);
      continue;
    }
    const BlockId id = registry.GetIdByTypeName(names[slot]);
    if (id == BLOCK_AIR)
    {
      CubatariumLogInfo("AssetGallery",
                        "skipping unresolved block=" + names[slot]);
      block_world.SetBlock(pos, BLOCK_AIR);
    }
    else
    {
      block_world.SetBlock(pos, id);
      asset_gallery_sample_positions.push_back(pos);
    }
    changed.push_back(pos);
  }
  std::unordered_set<glm::ivec3, IVec3Hash> modified_chunks;
  world->GetMeshService().MarkBlocksChunkDirtyBatchFromEdit(
      block_world, &registry, changed, modified_chunks, true, false);
  asset_gallery_page = page_index;
  CubatariumLogInfo("AssetGallery",
                    "page=" + std::to_string(page_index + 1) + "/" +
                        std::to_string(gallery_pages.size()) +
                        " blocks=" + std::to_string(names.size()));
}

void UFlightAssetGallery::Initialize(const std::shared_ptr<UCamera> &camera)
{
  if (!camera || gallery_pages.empty())
  {
    return;
  }
  camera->SetFreeMove(true);
  const glm::vec3 spawn = camera->GetPosition();
  const int center_x = static_cast<int>(std::floor(spawn.x));
  const int center_z = static_cast<int>(std::floor(spawn.z));
  asset_gallery_start_x =
      center_x - (kAssetGalleryCols - 1) * kAssetGallerySpacing / 2;
  asset_gallery_start_z =
      center_z - (kAssetGalleryRows - 1) * kAssetGallerySpacing / 2;
  asset_gallery_floor_y = static_cast<int>(std::floor(spawn.y)) - 2;
  for (int z = 0; z < kAssetGalleryRows * kAssetGallerySpacing; ++z)
  {
    for (int x = 0; x < kAssetGalleryCols * kAssetGallerySpacing; ++x)
    {
      if (const auto top = world->FindHighestSolidY(
              asset_gallery_start_x + x, asset_gallery_start_z + z))
      {
        asset_gallery_floor_y = (std::max)(asset_gallery_floor_y, *top);
      }
    }
  }
  BlockId floor_id = world->GetBlockRegistry().GetIdByTypeName("stone");
  if (floor_id == BLOCK_AIR)
  {
    floor_id = world->GetBlockRegistry().GetIdByTypeName("dirt");
  }
  if (floor_id == BLOCK_AIR)
  {
    CubatariumLogError("AssetGallery",
                       "no stone or dirt floor block available");
    return;
  }
  UBlockWorld &block_world = world->GetBlockWorld();
  std::vector<glm::ivec3> changed;
  changed.reserve(kAssetGalleryCols * kAssetGalleryRows *
                  kAssetGallerySpacing * kAssetGallerySpacing * 8);
  for (int z = 0; z < kAssetGalleryRows * kAssetGallerySpacing; ++z)
  {
    for (int x = 0; x < kAssetGalleryCols * kAssetGallerySpacing; ++x)
    {
      for (int dy = 1; dy <= 7; ++dy)
      {
        const glm::ivec3 clear_pos(asset_gallery_start_x + x,
                                   asset_gallery_floor_y + dy,
                                   asset_gallery_start_z + z);
        block_world.SetBlock(clear_pos, BLOCK_AIR);
        changed.push_back(clear_pos);
      }
      const glm::ivec3 floor_pos(asset_gallery_start_x + x,
                                 asset_gallery_floor_y,
                                 asset_gallery_start_z + z);
      block_world.SetBlock(floor_pos, floor_id);
      changed.push_back(floor_pos);
    }
  }
  std::unordered_set<glm::ivec3, IVec3Hash> modified_chunks;
  world->GetMeshService().MarkBlocksChunkDirtyBatchFromEdit(
      block_world, &world->GetBlockRegistry(), changed, modified_chunks, true,
      false);
  const glm::vec3 camera_pos(static_cast<float>(center_x) + 0.5f,
                             static_cast<float>(asset_gallery_floor_y) + 9.5f,
                             static_cast<float>(center_z) + 13.5f);
  camera->SetPosition(camera_pos);
  camera->SetOrientation(-90.0f, -32.0f);
  if (auto user = world->GetCurrentUser())
  {
    user->SetPosition(camera_pos);
    user->SetCameraOrientation(-90.0f, -32.0f);
  }
  world->SetWeatherAutoEnabled(false);
  world->SetWeather(UWorld::WeatherType::Clear, 0.0f);
  world->SetWeatherParticlesEnabled(false);
  world->SetWeatherOverlayEnabled(false);
  asset_gallery_initialized = true;
  InstallPage(0);
  CubatariumLogInfo(
      "AssetGallery",
      "initialized floor_y=" + std::to_string(asset_gallery_floor_y) +
          " origin=" + std::to_string(asset_gallery_start_x) + "," +
          std::to_string(asset_gallery_start_z));
}

} // namespace cutum
