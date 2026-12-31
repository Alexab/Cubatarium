#include "App/FpViewmodelController.h"

#include "App/QA/ApplicationNativeQa.h"
#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Visual/CarryPresentation.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Items/ItemPresentationMath.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Lighting/LightUtil.h"
#include "World/View/WorldViewSettings.h"

#include <cmath>
#include <cstdlib>
#include <optional>

namespace cutum
{

namespace
{

void ConfigureCarryContacts(FpViewmodelDrawParams &params, UWorld &world,
                            const UCreature &actor, const UCamera &camera)
{
  glm::vec3 right;
  glm::vec3 left;
  if (!ResolveCarryContacts(world, actor, right, left))
  {
    return;
  }
  const auto vp = camera.GetProjection() * camera.GetViewMatrix();
  const auto r = vp * glm::vec4(right, 1);
  const auto l = vp * glm::vec4(left, 1);
  if (r.w <= .001f || l.w <= .001f)
  {
    return;
  }
  params.CarryRightNdc = glm::vec2(r) / r.w;
  params.CarryLeftNdc = glm::vec2(l) / l.w;
  params.HasCarryContacts =
      std::isfinite(params.CarryRightNdc.x) &&
      std::isfinite(params.CarryRightNdc.y) &&
      std::isfinite(params.CarryLeftNdc.x) &&
      std::isfinite(params.CarryLeftNdc.y) &&
      glm::all(
          glm::lessThanEqual(glm::abs(params.CarryRightNdc), glm::vec2(2))) &&
      glm::all(
          glm::lessThanEqual(glm::abs(params.CarryLeftNdc), glm::vec2(2)));
}

} // namespace

UFpViewmodelController::UFpViewmodelController() = default;
UFpViewmodelController::~UFpViewmodelController() = default;

bool UFpViewmodelController::Initialize(
    std::shared_ptr<UItemDefinitionStorage> items,
    std::shared_ptr<UBlockDefinitionStorage> blocks,
    std::shared_ptr<UTextureCubeStorage> cubes,
    std::shared_ptr<UCreatureTextureStorage> creatureTextures,
    std::shared_ptr<UShaderManager> shaders)
{
  auto fpView = std::make_unique<UFpViewmodelRenderer>(
      std::move(items), std::move(blocks), std::move(cubes),
      std::move(creatureTextures), std::move(shaders));
  if (!fpView->Initialize())
  {
    return false;
  }
  Renderer = std::move(fpView);
  return true;
}

void UFpViewmodelController::Update(UWorld *world, double dt)
{
  if (!Renderer || !world)
  {
    return;
  }
  float yaw = 0.f;
  float pitch = 0.f;
  float speed = 0.f;
  if (auto cam = world->GetCurrentUserCamera())
  {
    yaw = cam->GetYaw();
    pitch = cam->GetPitch();
  }
  if (const UCreature *creature = world->GetControlledCreature())
  {
    speed = creature->GetLocomotionFacts().horizontalSpeed;
  }
  Renderer->Update(static_cast<float>(dt), yaw, pitch, speed);
}

float UFpViewmodelController::ComputeFpItemLight(UWorld &world,
                                                 const UCreature &actor)
{
  std::optional<glm::vec2> ready;
  const auto cell = WorldPosToBlock(actor.GetEyePosition());
  const auto sample =
      world.RequestSceneLightSample(cell, SceneLightConsumer::FirstPersonItem);
  if (sample.IsReady())
  {
    const auto packed = *sample.packed;
    ready = glm::vec2(UnpackSky(packed), UnpackBlock(packed)) /
            float(kMaxLightLevel);
  }
  const glm::vec2 light = UCreatureLightCache::Hold(
      FpLight.Acquire(actor.GetId(), world.GetCreatureGeneration(), 0), ready);
  const auto &env = world.GetEnvironmentState();
  return ItemWorldLightIntensity(
      light, env.DayNightFactor, env.MoonNightFactor,
      SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                               env.PrecipitationIntensity),
      world.GetLightingSettings().MinAmbient);
}

void UFpViewmodelController::DrawPlayerFpViewmodel(UWorld &world,
                                                   UGeometryEngine *geometry,
                                                   int width, int height)
{
  if (!Renderer)
  {
    return;
  }
  native_qa::BeginFpPerfTiming();
  if (const UCreature *creature = world.GetControlledCreature())
  {
    const auto &inv = creature->GetInventory();
    FpViewmodelDrawParams fpParams;
    fpParams.FramebufferW = width;
    fpParams.FramebufferH = height;
    fpParams.CarryHands = creature->CarryHandCount;
    fpParams.ActorId = creature->GetId();
    fpParams.WorldGeneration = world.GetCreatureGeneration();
    ConfigureCarryContacts(fpParams, world, *creature,
                           *world.GetCurrentUserCamera());
    fpParams.ThrowCharge = creature->ThrowCharge;
    fpParams.BowCharge = creature->BowCharge;
    fpParams.ItemUsePhase = creature->ActiveItemUsePhase();
    fpParams.ItemUseHeld = creature->ItemUse.Value > 0.f;
    fpParams.ItemLightIntensity = ComputeFpItemLight(world, *creature);
    fpParams.LightLegacyWorldItem = true;
    fpParams.LightWorldArms = true;
    fpParams.ItemLightDirection =
        glm::mat3(world.GetCurrentUserCamera()->GetViewMatrix()) *
        glm::vec3(-.4f, .8f, .6f);
    fpParams.HasAmmo =
        inv.IsCreative() || inv.Count(InventoryEntryKind::Item, "arrow") > 0;
    fpParams.Active =
        creature->CarryHandCount ? nullptr : inv.GetActiveEntryRef();
    fpParams.Offhand = (creature->CarryHandCount || creature->BowCharge > 0)
                           ? nullptr
                           : &inv.GetEquippedOffhand();
    fpParams.SpeciesId = creature->GetTypeId();
    fpParams.Appearance = world.GetResolvedAppearanceShared(*creature);
    if (const auto definitions = world.GetCreatureDefinitionStorage())
    {
      fpParams.Definition = definitions->Get(creature->GetTypeId());
    }
    const auto *visual = creature->GetVisual();
    if (creature->CarryHandCount > 0 && visual && visual->HasWorldCarryArms() &&
        geometry && geometry->GetRenderSettings().CreatureTexturedParts)
    {
      Renderer->ClearHeldVisual();
      Renderer->SetActiveItemHint({});
      native_qa::RecordWorldCarryAudit(world);
    }
    else
    {
      native_qa::DrawFpViewmodelWithAudit(*Renderer, fpParams);
    }
  }
  native_qa::EndFpPerfTiming();
}

void UFpViewmodelController::RenderIfEnabled(UWorld &world,
                                             UGeometryEngine *geometry,
                                             int width, int height,
                                             bool minimalOverlayForBench,
                                             bool paletteOpen)
{
  struct FpQaEnv
  {
    const char *FpSkin{nullptr};
    const char *FpItem{nullptr};
    const char *WorldUser{nullptr};
    const char *CreatureQaModels{nullptr};
  };
  static const FpQaEnv fpQaEnv = {
      std::getenv("CUBA_FLIGHT_QA_FP_SKIN"),
      std::getenv("CUBA_FLIGHT_QA_FP_ITEM"),
      std::getenv("CUBA_FLIGHT_QA_WORLD_USER"),
      std::getenv("CUBA_CREATURE_QA_MODELS")};
  if ((!minimalOverlayForBench || fpQaEnv.FpSkin || fpQaEnv.FpItem ||
       fpQaEnv.WorldUser) &&
      !paletteOpen && Renderer)
  {
    const WorldViewSettings &view = world.GetViewSettings();
    if (const char *qaItem = fpQaEnv.FpItem; qaItem && *qaItem)
    {
      InventoryEntryRef main{InventoryEntryKind::Item, qaItem, 1, false};
      FpViewmodelDrawParams params;
      params.FramebufferW = width;
      params.FramebufferH = height;
      params.Active = &main;
      params.SpeciesId = "human";
      if (const auto definitions = world.GetCreatureDefinitionStorage())
      {
        params.Definition = definitions->Get("human");
      }
      if (const auto *creature = world.GetControlledCreature())
      {
        params.Appearance = world.GetResolvedAppearanceShared(*creature);
      }
      Renderer->DrawWorldOverlay(params);
    }
    else if (const char *qaSkin = fpQaEnv.FpSkin;
             qaSkin && fpQaEnv.CreatureQaModels)
    {
      InventoryEntryRef main{InventoryEntryKind::Item, "wood_sword", 1, false};
      InventoryEntryRef offhand{InventoryEntryKind::Item, "wood_torch", 1,
                                false};
      FpViewmodelDrawParams fpParams;
      fpParams.FramebufferW = width;
      fpParams.FramebufferH = height;
      fpParams.Active = &main;
      fpParams.Offhand = &offhand;
      fpParams.SpeciesId = "human";
      if (const auto definitions = world.GetCreatureDefinitionStorage())
      {
        fpParams.Definition = definitions->Get("human");
        if (const auto skins = world.GetSkinDefinitionStorage())
        {
          fpParams.Appearance =
              std::make_shared<const ResolvedCreatureAppearance>(
                  ResolveCreatureAppearance(*definitions, *skins, "human",
                                            qaSkin));
        }
      }
      Renderer->DrawWorldOverlay(fpParams);
    }
    else if (ShouldDrawFpViewmodel(view) && world.GetCurrentUserCamera() &&
             world.GetCurrentUserCamera()->GetPerspective() ==
                 CameraPerspective::FirstPerson)
    {
      DrawPlayerFpViewmodel(world, geometry, width, height);
    }
  }
}

void UFpViewmodelController::NotifySwing(UWorld *world, FpSwingKind kind)
{
  if (world)
  {
    if (auto *actor = world->GetControlledCreature())
    {
      if (actor->GetTypeId() == "human")
      {
        actor->HumanMotion.actionRemaining = .28f;
      }
    }
  }
  if (Renderer)
  {
    Renderer->NotifySwing(kind);
  }
  if (kind == FpSwingKind::Melee && world)
  {
    if (const std::shared_ptr<UCamera> &camera = world->GetCurrentUserCamera())
    {
      const glm::vec3 eye = camera->GetPosition();
      UAudioEvent audio;
      audio.Kind = AudioEventKind::MeleeSwing;
      audio.X = eye.x;
      audio.Y = eye.y;
      audio.Z = eye.z;
      UAudioApi::Post(audio);
    }
  }
}

void UFpViewmodelController::NotifyUseVisual(const std::string &presetId,
                                             bool hold)
{
  if (Renderer)
  {
    Renderer->NotifyUseVisual(presetId, hold);
  }
}

void UFpViewmodelController::ClearHeldVisual()
{
  if (Renderer)
  {
    Renderer->ClearHeldVisual();
  }
}

void UFpViewmodelController::EndUseVisual()
{
  if (Renderer)
  {
    Renderer->EndUseVisual();
  }
}

} // namespace cutum
