#include "App/WorldAudioBridge.h"

#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Render/Camera/Camera.h"
#include "Render/Weather/WeatherExposure.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace cutum
{

void UWorldAudioBridge::Reset() noexcept
{
  AmbienceCooldown = 0.0;
  EmitterWorld = nullptr;
  Emitters.Reset();
}

void UWorldAudioBridge::StepEmitters(UWorld &world, const glm::vec3 &ear)
{
  if (EmitterWorld != &world)
  {
    EmitterWorld = &world;
    Emitters.Reset();
  }
  const UBlockWorld &blocks = world.GetBlockWorld();
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const auto cell = WorldPosToBlock(ear);
  BlockId last = BLOCK_AIR;
  AudioEmitterKind lastKind = AudioEmitterKind::None;
  bool lastFlowing = false;
  Emitters.Step(
      cell.x, cell.y, cell.z,
      [&](int x, int y, int z)
      {
        const glm::ivec3 pos(x, y, z);
        const BlockId id = blocks.GetBlock(pos);
        if (id == BLOCK_AIR)
        {
          return AudioEmitterKind::None;
        }
        if (id != last)
        {
          last = id;
          const std::string &name = registry.GetTypeNameById(id);
          lastFlowing = name == "mtg_water_flowing" ||
                        name == "mtg_river_water_flowing";
          lastKind = name == "water" || lastFlowing
                         ? AudioEmitterKind::Water
                     : name == "lava" || name == "mtg_lava_flowing"
                         ? AudioEmitterKind::Lava
                     : name == "torch" || name == "fire" ||
                             name == "furnace_lit"
                         ? AudioEmitterKind::Fire
                         : AudioEmitterKind::None;
        }
        if (lastKind == AudioEmitterKind::Water && !lastFlowing &&
            blocks.GetFluidState(pos).IsSource())
        {
          return AudioEmitterKind::None;
        }
        if (lastKind == AudioEmitterKind::Water ||
            lastKind == AudioEmitterKind::Lava)
        {
          const bool open =
              blocks.GetBlock(pos + glm::ivec3(0, 1, 0)) == BLOCK_AIR ||
              blocks.GetBlock(pos + glm::ivec3(1, 0, 0)) == BLOCK_AIR ||
              blocks.GetBlock(pos - glm::ivec3(1, 0, 0)) == BLOCK_AIR ||
              blocks.GetBlock(pos + glm::ivec3(0, 0, 1)) == BLOCK_AIR ||
              blocks.GetBlock(pos - glm::ivec3(0, 0, 1)) == BLOCK_AIR;
          if (!open)
          {
            return AudioEmitterKind::None;
          }
        }
        return lastKind;
      });
}

void UWorldAudioBridge::PublishAmbience(UWorld &world, bool inGame) const
{
  AudioAmbienceSnapshot ambience{};
  const glm::vec3 probe = world.GetCurrentUserCamera()
                              ? world.GetCurrentUserCamera()->GetPosition()
                              : world.GetSpawnPoint();
  const auto environment = world.SampleBiomeEnvironmentAt(probe);
  const auto weather = world.SampleWeatherAt(probe);
  const auto pack = UWorldGenPack::GetSnapshot();
  auto addBiome = [&](const std::string &key, float weight)
  {
    if (key.empty() || weight <= 0.f)
    {
      return;
    }
    AudioAmbienceSnapshot::Layer next;
    std::snprintf(next.Id, sizeof(next.Id), "%s", key.c_str());
    next.Weight = weight;
    for (auto &layer : ambience.Biomes)
    {
      if (next.Weight > layer.Weight)
      {
        std::swap(next, layer);
      }
    }
  };
  addBiome(world.CaveBiomeAt(probe).key, 1.f);
  if (!ambience.Biomes[0].Weight)
  {
    for (const auto &entry : environment.BiomeWeights.entries)
    {
      const auto *key = pack && pack->BiomeRegistry
                            ? pack->BiomeRegistry->Key(entry.biome)
                            : nullptr;
      addBiome(key ? *key : BiomeKeyForHandle(entry.biome), entry.weight);
    }
  }
  std::snprintf(ambience.BiomeId, sizeof(ambience.BiomeId), "%s",
                ambience.Biomes[0].Id);
  ambience.Wind = weather.WindStrength;
  ambience.Rain = weather.PrecipitationIntensity;
  ambience.Snow = weather.SnowFraction;
  ambience.SkyExposure =
      SampleSkyExposure01(UWorldRenderReadAdapter(world), probe);
  ambience.Submerged = world.IsCameraInsideFluid(probe);
  const auto &environmentConfig = world.GetEnvironmentConfig();
  ambience.Storm =
      world.IsWeatherAutoEnabled() &&
              !environmentConfig.WeatherRuntime.ManualOverride
          ? weather.PrecipitationIntensity >= .75f && weather.SnowFraction < .5f
          : world.GetWeatherName() == "storm";
  if (const auto *actor = world.GetControlledCreature())
  {
    const auto &inv = actor->GetInventory();
    const auto *active = inv.GetActiveEntryRef();
    const auto &off = inv.GetEquippedOffhand();
    ambience.Torch = (active && active->Id == "wood_torch") ||
                     (!off.empty && off.Id == "wood_torch");
  }
  std::copy(Emitters.Get().begin(), Emitters.Get().end(),
            std::begin(ambience.Emitters));
  ambience.InGame = inGame;
  ambience.IsNight = world.IsNightTime();
  ambience.Valid = true;
  UAudioApi::UpdateAmbience(ambience);
}

void UWorldAudioBridge::Update(UWorld *world, double dt, bool inGame)
{
  if (!world)
  {
    if (AmbienceCooldown >= 0.0)
    {
      UAudioApi::UpdateAmbience({});
      AmbienceCooldown = -1.0;
    }
    return;
  }

  if (const std::shared_ptr<UCamera> &camera = world->GetCurrentUserCamera())
  {
    const glm::vec3 position = camera->GetPosition();
    const glm::vec3 front = camera->GetFront();
    const glm::vec3 up = camera->GetUp();
    AudioListenerSnapshot listener;
    listener.X = position.x;
    listener.Y = position.y;
    listener.Z = position.z;
    listener.FwdX = front.x;
    listener.FwdY = front.y;
    listener.FwdZ = front.z;
    listener.UpX = up.x;
    listener.UpY = up.y;
    listener.UpZ = up.z;
    listener.Valid = true;
    UAudioApi::UpdateListener(listener);

    if (inGame)
    {
      StepEmitters(*world, position);
    }
  }

  AmbienceCooldown = AmbienceCooldown < 0.0 ? 0.25 : AmbienceCooldown + dt;
  if (AmbienceCooldown >= 0.25)
  {
    AmbienceCooldown = 0.0;
    PublishAmbience(*world, inGame);
  }
}

} // namespace cutum
