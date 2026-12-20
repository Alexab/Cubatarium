#pragma once
#include "App/Application.h"
#include "App/Platform/InputManager.h"
#include "App/Platform/IUPlatformPaths.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/NameStorageSource.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Visual/CarryPresentation.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonTypes.h"
#include "Creatures/Visual/CreatureEquipmentFit.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Items/FpViewmodelRenderer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemDrawRequest.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Items/ItemSurfaceRenderer.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Items/LegacyPhysicalCargoDrawAudit.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Render/Camera/Camera.h"
#include "Render/GlIncludes.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Test/Native/FpToolDepthReadback.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include "Test/Native/SkinnedRatCapture.h"
#include "Test/Native/RigidWalkerCapture.h"
#include "Test/Native/NaturalWornAtlasReadback.h"
#include "ThirdParty/stb_image_write.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace cutum
{
/// Opt-in actual-world presentation capture. The runner restores the dedicated
/// QA world; no synthetic preview or alternate item renderer is involved.
class UItemWorldVisualQa
{
public:
  UItemWorldVisualQa(UWorld &world, const std::filesystem::path &path)
      : World(world), Path(path)
  {
    if (world.GetWorldName().size() < 2 ||
        world.GetWorldName().substr(world.GetWorldName().size() - 2) != "QA")
      throw std::runtime_error(
          "World item capture requires a dedicated QA world");
    std::ifstream input(path.parent_path() / "request.json");
    input >> Request;
    Ids = Request.at("ids").get<std::vector<std::string>>();
    Interaction = Request.value("interaction", std::string{});
    Subject = Request.value("subject", "item");
    PinActor = Request.value("pin_actor", true);
    RequireLegacyFp = Request.value("require_legacy_fp", false);
    RequireLegacyLoose = Request.value("require_legacy_loose", false);
    ObserveLegacyLoose = RequireLegacyLoose || Request.value("observe_legacy_loose", false);
    RequireLegacyHeldCarrier = Request.value("require_legacy_held_carrier", false);
    RequireLegacyHeldCarrierOcclusion = Request.value("require_legacy_held_carrier_occlusion", false);
    RequireLegacyPhysicalCargo = Request.value("require_legacy_physical_cargo", false);
    RequireNaturalWorn = Request.value("require_natural_worn", false);
    RequireNaturalLegacyWorn = Request.value("require_natural_legacy_worn", false);
    if (Ids.empty())
      throw std::runtime_error("World item capture has no IDs");
    if ((RequireNaturalWorn || RequireNaturalLegacyWorn) &&
        (RequireNaturalWorn == RequireNaturalLegacyWorn || Ids.size() != 1 ||
         Ids.front() != (RequireNaturalLegacyWorn ? "qa_legacy_leather_head" : "leather_head") ||
         PinActor || Subject != "item" ||
         !Interaction.empty() || RequireLegacyFp || ObserveLegacyLoose || RequireLegacyHeldCarrier ||
         RequireLegacyPhysicalCargo || Request.value("require_modern_fp_tool", false) ||
         Request.value("require_fp_tool_occlusion", false) || Request.value("perspective", "first") != "front" ||
         Request.value("hand", "right") != "right" || Request.value("mode", "creative") != "creative" ||
         Request.value("body", "male") != "male" || Request.at("light") != "interior-lit" ||
         Request.at("width") != 1600 || Request.at("height") != 900 || Request.at("scale") != 1))
      throw std::runtime_error("Natural worn capture requires its fixed unpinned front head-armor room");
    if (RequireNaturalLegacyWorn)
    {
      const auto *definitions = world.GetItemDefinitionStorage();
      const auto *definition = definitions ? definitions->Get("qa_legacy_leather_head") : nullptr;
      if (!definition || definition->ModelPath != "models/items/leather_head/_itemgen_reference/model.gltf")
        throw std::runtime_error("Legacy head armor requires its ordinary isolated definition and genuine archive path");
    }
    if (RequireLegacyHeldCarrierOcclusion && !RequireLegacyHeldCarrier)
      throw std::runtime_error("Legacy held carrier occlusion requires the original carrier capture");
    if (RequireLegacyPhysicalCargo &&
        (Ids.size() != 1 || Ids.front() != "raw_meat" || PinActor || Subject != "item" ||
         Interaction != "throw" || RequireLegacyFp || ObserveLegacyLoose || RequireLegacyHeldCarrier ||
         Request.value("require_modern_fp_tool", false) || Request.value("require_fp_tool_occlusion", false) ||
         Request.value("hand", "right") != "right" || Request.value("perspective", "first") != "first" ||
         Request.value("mode", "creative") != "creative" || Request.value("body", "male") != "male" ||
         Request.at("light") != "interior-lit" || Request.at("width") != 1600 || Request.at("height") != 900))
      throw std::runtime_error("Legacy physical cargo capture requires the fixed unpinned first-person grabbed stage");
    if (RequireLegacyHeldCarrier &&
        (Ids.size() != 1 || Ids.front() != "raw_meat" || PinActor ||
         Subject != "item" || !Interaction.empty() || RequireLegacyFp ||
         ObserveLegacyLoose || Request.value("require_modern_fp_tool", false) ||
         Request.value("require_fp_tool_occlusion", false) ||
         Request.value("hand", "right") != "right" ||
         Request.value("perspective", "first") != "front" ||
         Request.value("mode", "creative") != "creative" ||
         Request.value("body", "male") != "male" || Request.at("light") != "interior-lit" ||
         Request.at("width") != 1600 || Request.at("height") != 900))
      throw std::runtime_error("Legacy held carrier capture requires the fixed unpinned TP front room");
    if (Request.value("require_modern_fp_tool", false))
    {
      const auto light = Request.at("light").get<std::string>();
      if (Ids.size() != 1 || Ids.front() != "wood_pickaxe" ||
          PinActor || Subject != "item" || !Interaction.empty() ||
          Request.value("hand", "right") != "right" ||
          Request.value("perspective", "first") != "first" ||
          (light != "interior-lit" && light != "interior-dark"))
        throw std::runtime_error("Modern FP tool capture requires the fixed unpinned wood_pickaxe room");
      ModernFpTool = std::make_unique<ItemSurfaceFieldFrame>();
    }
    if (Request.value("require_fp_tool_occlusion", false))
    {
      if (!ModernFpTool || Request.at("width") != 1600 || Request.at("height") != 900)
        throw std::runtime_error("FP tool occlusion capture requires the fixed 1600x900 tool profile");
      ModernFpOcclusion = std::make_unique<NativeFpToolOcclusion>();
    }
    if (Request.value("require_fp_arm_material", false))
    {
      if (!ModernFpOcclusion || Request.at("light") != "interior-lit" ||
          Request.value("body", "male") != "male" || Request.at("scale") != 1 ||
          Request.value("mode", "creative") != "creative")
        throw std::runtime_error("FP arm material capture requires the fixed lit male tool profile");
      ModernFpOcclusion->Material = std::make_unique<FpArmMaterialAudit>();
    }
    if (Request.value("require_fp_held_block_material", false))
    {
      if (ModernFpOcclusion || ModernFpTool || RequireLegacyFp || ObserveLegacyLoose ||
          RequireLegacyHeldCarrier || RequireLegacyPhysicalCargo || RequireNaturalWorn ||
          RequireNaturalLegacyWorn || Ids.size() != 1 || Ids.front() != "stone" ||
          Subject != "block" || PinActor || !Interaction.empty() ||
          Request.value("perspective", "first") != "first" ||
          Request.value("hand", "right") != "right" ||
          Request.value("body", "male") != "male" ||
          Request.value("mode", "creative") != "creative" ||
          Request.at("light") != "interior-lit" || Request.at("scale") != 1 ||
          Request.at("width") != 1600 || Request.at("height") != 900)
        throw std::runtime_error("FP held block capture requires the fixed unpinned lit stone profile");
      ModernFpOcclusion = std::make_unique<NativeFpToolOcclusion>();
      ModernFpOcclusion->Block = std::make_unique<FpHeldBlockAudit>();
    }
    if (Request.value("require_fp_procedural_material", false))
    {
      if (ModernFpOcclusion || ModernFpTool || RequireLegacyFp || ObserveLegacyLoose ||
          RequireLegacyHeldCarrier || RequireLegacyPhysicalCargo || RequireNaturalWorn ||
          RequireNaturalLegacyWorn || Ids.size() != 1 || Ids.front() != "wood_pickaxe" ||
          Subject != "item" || PinActor || !Interaction.empty() ||
          Request.value("perspective", "first") != "first" ||
          Request.value("hand", "right") != "right" ||
          Request.value("body", "male") != "male" ||
          Request.value("mode", "creative") != "creative" ||
          Request.at("light") != "interior-lit" || Request.at("scale") != 1 ||
          Request.at("width") != 1600 || Request.at("height") != 900)
        throw std::runtime_error("FP procedural capture requires the fixed unpinned lit tool profile");
      ModernFpOcclusion = std::make_unique<NativeFpToolOcclusion>();
      ModernFpOcclusion->Procedural = std::make_unique<FpProceduralHeldAudit>();
    }
    if (Request.value("require_skinned_rat_material", false))
    {
      if (ModernFpOcclusion || ModernFpTool || RequireLegacyFp || ObserveLegacyLoose ||
          RequireLegacyHeldCarrier || RequireLegacyPhysicalCargo || RequireNaturalWorn ||
          RequireNaturalLegacyWorn || Ids.size() != 1 || Ids.front() != "rat" ||
          Subject != "creature" || PinActor || !Interaction.empty() ||
          Request.value("perspective", "first") != "first" ||
          Request.value("hand", "right") != "right" || Request.value("body", "male") != "male" ||
          Request.value("mode", "creative") != "creative" || Request.at("light") != "interior-lit" ||
          Request.at("scale") != 1 || Request.at("width") != 1600 || Request.at("height") != 900)
        throw std::runtime_error("Skinned rat capture requires its fixed unpinned ordinary creature profile");
      SkinnedRat = std::make_unique<NativeSkinnedRatCapture>();
    }
    if (Request.value("require_rigid_parts_material", false))
    {
      if (SkinnedRat || ModernFpOcclusion || ModernFpTool || RequireLegacyFp || ObserveLegacyLoose ||
          RequireLegacyHeldCarrier || RequireLegacyPhysicalCargo || RequireNaturalWorn ||
          RequireNaturalLegacyWorn || Ids.size() != 1 || Ids.front() != "rigid_demo_walker" ||
          Subject != "creature" || PinActor || !Interaction.empty() ||
          Request.value("perspective", "first") != "first" ||
          Request.value("hand", "right") != "right" || Request.value("body", "male") != "male" ||
          Request.value("mode", "creative") != "creative" || Request.at("light") != "interior-lit" ||
          Request.at("scale") != 1 || Request.at("width") != 1600 || Request.at("height") != 900)
        throw std::runtime_error("Rigid walker capture requires its fixed unpinned ordinary creature profile");
      RigidWalker = std::make_unique<NativeRigidWalkerCapture>();
    }
    auto *actor = world.GetControlledCreature();
    auto camera = world.GetCurrentUserCamera();
    if (!actor || !camera || actor->GetTypeId() != "human")
      throw std::runtime_error("World item capture requires a human");
    auto appearance = actor->GetHumanAppearance();
    appearance.bodyVariant = Request.value("body", "male");
    actor->SetHumanAppearance(appearance);
    std::vector<uint64_t> others;
    world.ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.GetId() != actor->GetId() && c.GetId() != CargoCreature)
            others.push_back(c.GetId());
        });
    for (auto id : others)
      world.RemoveCreature(id);
    Base = WorldPosToBlock(actor->GetBodyOrigin()) - glm::ivec3(0, 1, 0);
    const auto stone = world.GetBlockRegistry().GetIdByTypeName("stone");
    std::vector<glm::ivec3> edits;
    for (int x = -5; x <= 5; ++x)
      for (int z = -4; z <= 10; ++z)
        for (int y = 0; y <= 5; ++y)
        {
          const auto pos = Base + glm::ivec3(x, y, z);
          const bool room =
              Request.at("light").get<std::string>().find("interior") == 0;
          const auto block = y == 0 || (room && (y == 5 || x == -5 || x == 5 ||
                                                 z == -4 || z == 10))
                                 ? stone
                                 : BLOCK_AIR;
          if (world.GetBlockWorld().GetBlock(pos) != block)
          {
            world.GetBlockWorld().SetBlock(pos, block);
            edits.push_back(pos);
          }
        }
    world.RelightPlayerEdit(edits, Base.y);
    world.InvalidateBlockMesh();
    if (Request.at("light") == "interior-lit" &&
        !world.AddObject("torch",
                         glm::vec3(Base) + glm::vec3(-.5f, 1.5f, 1.5f)))
      throw std::runtime_error("Cannot place the real room light source");
    world.SetGameMode(Request.value("mode", "creative") == "survival"
                          ? WorldGameMode::Survival
                          : WorldGameMode::Creative);
    world.SetTimeOfDayNormalized(Request.at("light") == "night" ? .85f : .35f);
    world.SetTimeFrozen(true);
    world.SetWeatherAutoEnabled(false);
    world.SetWeatherByName("clear", 0.f);
    while (camera->GetPerspective() != CameraPerspective::FirstPerson)
      camera->CycleFpsPerspective();
    if (Request.value("perspective", "first") != "first")
      camera->CycleFpsPerspective();
    if (Request.value("perspective", "first") == "front")
      camera->CycleFpsPerspective();
    camera->ResetAllKeyStatus();
    Report = {{"passed", false},
              {"scope", RequireLegacyPhysicalCargo ? "actual world legacy physical cargo at the grabbed stage"
                        : RequireLegacyHeldCarrier ? "actual world TP inventory-held carrier rendering"
                                                   : "actual world FP and physical drop rendering"},
              {"request", Request},
              {"frames", nlohmann::json::array()}};
    if (!PinActor)
      Report["initial_positions"] = Positions(*actor, *camera);
    Started = Clock::now();
    SetItem(world);
  }
  void Update(UWorld &world)
  {
    if (Done)
      return;
    auto *actor = world.GetControlledCreature();
    auto camera = world.GetCurrentUserCamera();
    std::vector<uint64_t> others;
    world.ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.GetId() != actor->GetId() && c.GetId() != CargoCreature)
            others.push_back(c.GetId());
        });
    for (auto id : others)
      world.RemoveCreature(id);
    const auto feet = PinActor ? glm::vec3(Base) + glm::vec3(0, .501f, 0)
                               : actor->GetBodyOrigin();
    if (PinActor)
      actor->SetBodyOrigin(feet);
    std::optional<glm::vec3> aim;
    if (Subject == "creature" && Stage == 0)
    {
      if (auto *target = world.GetCreature(CargoCreature))
      {
        if (PinActor)
          target->SetBodyOrigin(feet + glm::vec3(0, 0, 1.7f));
        aim = target->GetCollisionVolume().center;
      }
    }
    else if (ObserveLegacyLoose && Subject == "item" && Stage == 0 && BodyId > 0)
    {
      const auto bodies = UWorldItemSystem::Instance().GetItems();
      const auto body = std::find_if(bodies.begin(), bodies.end(),
                                     [&](const auto &item) { return item.id == BodyId; });
      if (body != bodies.end())
        aim = body->position;
    }
    if (aim)
    {
      const auto d = *aim - (feet + actor->GetEyeOffset());
      Yaw = glm::degrees(std::atan2(d.z, d.x));
      Pitch = glm::degrees(std::atan2(d.y, glm::length(glm::vec2(d.x, d.z))));
    }
    actor->SetOrientation(ModelYawFromCameraYaw(Yaw), Pitch);
    if (PinActor)
      camera->SetPosition(feet + actor->GetEyeOffset());
    camera->SetOrientation(Yaw, Pitch);
    if (Interaction == "utility" && UtilityPending &&
        UtilityDispatchWait-- <= 0)
    {
      DispatchUtility(world);
      UtilityPending = false;
      ItemStarted = Clock::now();
    }
    Ready = true;
    for (int x = -1; x <= 1; ++x)
      for (int z = -1; z <= 1; ++z)
        Ready = Ready && world.IsColumnVisualReady(glm::ivec2(
                             UChunkManager::WorldToChunk(Base).x + x,
                             UChunkManager::WorldToChunk(Base).z + z));
  }
  static nlohmann::json MatrixJson(const glm::mat4 &matrix)
  {
    auto result = nlohmann::json::array();
    for (int c = 0; c < 4; ++c)
      for (int r = 0; r < 4; ++r)
        result.push_back(matrix[c][r]);
    return result;
  }
  void RecordWorldItems(const std::vector<ItemSurfaceDrawAudit> &items)
  {
    WorldItems = nlohmann::json::array();
    for (const auto &item : items)
      WorldItems.push_back(
          {{"path", item.Path.generic_string()},
           {"model_world", MatrixJson(item.Model)},
           {"right_grip",
            {item.Asset->Grip.RightGrip.x, item.Asset->Grip.RightGrip.y,
             item.Asset->Grip.RightGrip.z}},
           {"left_grip",
            {item.Asset->Grip.LeftGrip.x, item.Asset->Grip.LeftGrip.y,
             item.Asset->Grip.LeftGrip.z}},
           {"first_node", item.Asset->Nodes.front().Name},
           {"visible_primitives", item.VisiblePrimitives}});
  }
  std::unique_ptr<LegacyLooseItemDrawAudit> CreateLegacyLooseAudit() const
  {
    if (!ObserveLegacyLoose || Done || BodyId <= 0)
      return {};
    auto audit = std::make_unique<LegacyLooseItemDrawAudit>();
    audit->BodyId = BodyId;
    return audit;
  }
  std::unique_ptr<LegacyHeldCarrierDrawAudit> CreateLegacyHeldCarrierAudit() const
  {
    if (!RequireLegacyHeldCarrier || Done || !Ready)
      return {};
    const auto *actor = World.GetControlledCreature();
    const auto *active = actor ? actor->GetInventory().GetActiveEntryRef() : nullptr;
    if (!active || active->empty || active->Id != "raw_meat" || active->instanceId == 0)
      return {};
    auto audit = std::make_unique<LegacyHeldCarrierDrawAudit>();
    audit->Actor = actor->GetId();
    audit->ExpectedInstance = active->instanceId;
    audit->AuditSequence = RenderFrameSequence + 1;
    if (RequireLegacyHeldCarrierOcclusion && Seconds(Started) >= 5. &&
        Seconds(ItemStarted) >= StageDelay())
      audit->Occlusion = std::make_unique<LegacyHeldCarrierOcclusionAudit>();
    return audit;
  }
  std::unique_ptr<LegacyPhysicalCargoDrawAudit> CreateLegacyPhysicalCargoAudit() const
  {
    if (!RequireLegacyPhysicalCargo || Done || !Ready || Stage != 4 ||
        Seconds(ItemStarted) < StageDelay())
      return {};
    const auto *actor = World.GetControlledCreature();
    if (!actor || BodyId <= 0 || Original.instanceId == 0)
      return {};
    auto audit = std::make_unique<LegacyPhysicalCargoDrawAudit>();
    audit->BodyId = BodyId;
    audit->Actor = actor->GetId();
    audit->ItemInstance = Original.instanceId;
    audit->AuditSequence = RenderFrameSequence + 1;
    return audit;
  }
  void RecordLegacyPhysicalCargoAudit(const LegacyPhysicalCargoDrawAudit &audit)
  {
    using Json = nlohmann::json;
    const Json identity{{"actor_id", audit.Actor}, {"item_instance", audit.ItemInstance},
                        {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
                        {"capture_sequence", audit.AuditSequence}, {"body_id", audit.BodyId}};
    PendingLegacyPhysicalCargo = identity;
    auto primitives = Json::array();
    for (size_t i = 0; i < audit.Primitives.size(); ++i)
    {
      const auto &draw = audit.Primitives[i];
      auto issue = identity;
      issue.update({{"queue_index", audit.CargoRangeFirst + i}, {"mesh_hash", draw.MeshHash},
                    {"index_count", draw.IndexCount}, {"issues", draw.Issues},
                    {"program", draw.Program}, {"texture", draw.Texture}, {"submitted_texture", draw.SubmittedTexture},
                    {"submitted_mvp", MatrixJson(draw.SubmittedMvp)}, {"bound_mvp", MatrixJson(draw.Mvp)},
                    {"uniforms_present", draw.UniformsPresent},
                    {"stamped_sky_block", {audit.StampedLights[i].x, audit.StampedLights[i].y}},
                    {"stamped_fog", audit.StampedFog[i]},
                    {"uniform_sky_block", {draw.Light.x, draw.Light.y}}, {"uniform_lit_enabled", draw.LitEnabled},
                    {"uniform_tint", {draw.Tint.r, draw.Tint.g, draw.Tint.b, draw.Tint.a}},
                    {"uniform_fog_factor", draw.FogFactor}, {"uniform_fog_enabled", draw.FogEnabled},
                    {"uniform_fog_color", {draw.FogColor.r, draw.FogColor.g, draw.FogColor.b}},
                    {"uniform_env_min_ambient", draw.EnvMinAmbient}, {"uniform_env_day_factor", draw.EnvDayFactor},
                    {"uniform_env_night_factor", draw.EnvNightFactor}, {"uniform_env_sky_light_scale", draw.EnvSkyLightScale}});
      primitives.push_back(std::move(issue));
    }
    const auto &sample = audit.Sample;
    PendingLegacyPhysicalCargo.update(
        {{"creature_generation", audit.CreatureGeneration}, {"observer_inline_bytes", sizeof(audit)},
         {"admissions", audit.Admissions}, {"sample_requests", audit.SampleRequests},
         {"actor_range", {audit.ActorRangeFirst, audit.ActorRangeEnd}},
         {"cargo_range", {audit.CargoRangeFirst, audit.CargoRangeEnd}},
         {"body_position", {audit.BodyPosition.x, audit.BodyPosition.y, audit.BodyPosition.z}},
         {"rounded_cell_solid", audit.RoundedCellSolid}, {"framebuffer_srgb", audit.FramebufferSrgb},
         {"sample", {{"cell", {audit.Cell.x, audit.Cell.y, audit.Cell.z}}, {"physical", audit.Physical},
                     {"ready", sample.IsReady()}, {"state", static_cast<int>(sample.state)},
                     {"packed", sample.packed ? Json(int(*sample.packed)) : Json{}},
                     {"field_incarnation", sample.field_incarnation}, {"field_revision", sample.field_revision}}},
         {"environment", {{"day_night_factor", audit.DayNightFactor}, {"moon_night_factor", audit.MoonNightFactor},
                          {"weather_sky_attenuation", audit.WeatherSkyAttenuation},
                          {"precipitation_intensity", audit.PrecipitationIntensity}, {"min_ambient", audit.MinAmbient},
                          {"distance_fog", audit.DistanceFog}}},
         {"primitives", std::move(primitives)}});
    PendingLegacyPhysicalCargo["occlusion"] = RecordLegacyActorOcclusion(
        identity, audit.Occlusion, audit.ActorRangeFirst, audit.ActorRangeEnd,
        "legacy-physical-cargo.depth-f32", "legacy-physical-cargo-depth-refusal.json", "legacy-physical-cargo-depth-refusal.v1");
  }
  SkinnedCreatureFieldAudit *CreateSkinnedRatAudit()
  {
    if (!SkinnedRat || SkinnedRat->Started || Done || !Ready ||
        Seconds(Started) < 5. || Seconds(ItemStarted) < StageDelay())
      return nullptr;
    const auto *target = World.GetCreature(CargoCreature);
    const auto camera = World.GetCurrentUserCamera();
    Require(target && target->GetTypeId() == "rat" && !target->ExternalMotion && camera,
            "skinned rat retains ordinary world locomotion and camera");
    auto &owner = *SkinnedRat;
    owner.Started = true;
    owner.Folder = Path.parent_path();
    const auto lens = camera->GetPerspectiveLens();
    owner.Context = {{"room_base", {Base.x,Base.y,Base.z}},
        {"initial_actor_positions", Report.at("initial_positions")},
        {"controlled_actor_id", World.GetControlledCreature()->GetId()},
        {"camera", {{"position", NativeSkinnedRatCapture::V3(camera->GetRenderPosition())},
                    {"front", NativeSkinnedRatCapture::V3(camera->GetFront())},
                    {"world_up", NativeSkinnedRatCapture::V3(camera->GetWorldUp())},
                    {"fov_deg", lens.VerticalFovDegrees}, {"aspect_ratio", lens.AspectRatio},
                    {"near_plane", lens.NearPlane}, {"far_plane", lens.FarPlane},
                    {"view", MatrixJson(camera->GetViewMatrix())}, {"projection", MatrixJson(camera->GetProjection())}}}};
    auto &audit = owner.Audit;
    audit.Actor = target->GetId();
    audit.CaptureSequence = RenderFrameSequence + 1;
    audit.WorldEpoch = World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit.FrameEpoch = World.GetStreamingFrameEpoch();
    audit.CreatureGeneration = World.GetCreatureGeneration();
    audit.RecordOwner = &owner;
    audit.RecordStage = [](void *context, SkinnedCreatureDrawStage stage) {
      static_cast<NativeSkinnedRatCapture *>(context)->Record(stage);
    };
    return &audit;
  }

  void RecordSkinnedRatAudit(SkinnedCreatureFieldAudit &audit)
  {
    PendingSkinnedRat = SkinnedRat->Serialize();
    // Persist a typed failed observation before refusing a nonqualified draw.
    Report["skinned_rat_observation"] = PendingSkinnedRat;
    const bool qualified = audit.PoseUpdates == 1 && audit.Admissions == 1 && audit.QueuedMatches == 1 &&
        audit.Stamps == 1 && audit.Issues == 1 && audit.Issue.Issues == 1 && audit.LocalLight &&
        audit.QueueKeyQualified && audit.Light.Requests == 1 && audit.Light.Physical && audit.Light.Sample.IsReady() &&
        audit.Light.Sample.state == SceneLightState::Computed && audit.Light.Sample.field_incarnation != 0 &&
        audit.Light.Sample.field_revision != 0 &&
        audit.Gpu.Supported && audit.Gpu.Readback && audit.Gpu.BufferStateRestored &&
        audit.PaletteGpu.CpuCount == 17 && audit.PaletteGpu.ReadCount == 17 && SkinnedRat->Stages.size() == 2;
    audit.Visual = nullptr;
    audit.Primitive = nullptr;
    audit.Palette = nullptr;
    audit.Issue.Mesh = nullptr;
    audit.RecordOwner = nullptr;
    audit.RecordStage = nullptr;
    Require(qualified, "one source-pose own-field queued rat issues one qualified actual skinned primitive");
    Report.erase("skinned_rat_observation");
  }

  RigidCreatureFieldAudit *CreateRigidWalkerAudit()
  {
    if (!RigidWalker || RigidWalker->Started || Done || !Ready ||
        Seconds(Started) < 5. || Seconds(ItemStarted) < StageDelay())
      return nullptr;
    const auto *target = World.GetCreature(CargoCreature);
    const auto camera = World.GetCurrentUserCamera();
    Require(target && target->GetTypeId() == "rigid_demo_walker" && !target->ExternalMotion && camera,
            "rigid walker retains ordinary world locomotion and camera");
    auto &owner = *RigidWalker;
    owner.Started = true;
    owner.Folder = Path.parent_path();
    const auto lens = camera->GetPerspectiveLens();
    owner.Context = {{"room_base", {Base.x,Base.y,Base.z}},
        {"initial_actor_positions", Report.at("initial_positions")},
        {"controlled_actor_id", World.GetControlledCreature()->GetId()},
        {"camera", {{"position", NativeRigidWalkerCapture::V3(camera->GetRenderPosition())},
                    {"front", NativeRigidWalkerCapture::V3(camera->GetFront())},
                    {"world_up", NativeRigidWalkerCapture::V3(camera->GetWorldUp())},
                    {"fov_deg", lens.VerticalFovDegrees}, {"aspect_ratio", lens.AspectRatio},
                    {"near_plane", lens.NearPlane}, {"far_plane", lens.FarPlane},
                    {"view", MatrixJson(camera->GetViewMatrix())}, {"projection", MatrixJson(camera->GetProjection())}}}};
    auto &audit = owner.Audit;
    audit.Actor = target->GetId();
    audit.CaptureSequence = RenderFrameSequence + 1;
    audit.WorldEpoch = World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit.FrameEpoch = World.GetStreamingFrameEpoch();
    audit.CreatureGeneration = World.GetCreatureGeneration();
    audit.RecordOwner = &owner;
    audit.RecordStage = [](void *context, RigidCreatureDrawStage stage) {
      static_cast<NativeRigidWalkerCapture *>(context)->Record(stage);
    };
    return &audit;
  }

  void RecordRigidWalkerAudit(RigidCreatureFieldAudit &audit)
  {
    PendingRigidWalker = RigidWalker->Serialize();
    Report["rigid_walker_observation"] = PendingRigidWalker;
    const bool partsQualified = std::all_of(audit.Parts.begin(), audit.Parts.end(), [](const auto &part) {
      return part.Issue.Issues == 1 && part.Issue.IndexCount == 36 && part.Issue.UniformsPresent &&
             part.Gpu.Supported && part.Gpu.Readback && part.Gpu.BufferStateRestored &&
             part.Gpu.CpuHashes == part.Gpu.GpuHashes && part.Gpu.Cull;
    });
    const bool qualified = !audit.Refusal && audit.PoseUpdates == 1 && audit.Admissions == 10 &&
        audit.Stamps == 10 && audit.Issues == 10 && audit.QueueKeysQualified && audit.LocalLight &&
        audit.Light.Requests == 1 && audit.Light.Physical && audit.Light.Sample.IsReady() &&
        audit.Light.Sample.state == SceneLightState::Computed && audit.Light.Sample.field_incarnation != 0 &&
        audit.Light.Sample.field_revision != 0 && partsQualified &&
        RigidWalker->Stages.size() == 2 && RigidWalker->TextureReadbacks.size() == 6;
    audit.Visual = nullptr;
    for (auto &part : audit.Parts) part.Issue.Mesh = nullptr;
    audit.RecordOwner = nullptr;
    audit.RecordStage = nullptr;
    Require(qualified, "one source-pose own-field queued walker issues ten qualified actual rigid parts");
    Report.erase("rigid_walker_observation");
  }

  std::unique_ptr<NaturalWornBodyFieldAudit> CreateNaturalWornBodyAudit() const
  {
    if (!(RequireNaturalWorn || RequireNaturalLegacyWorn) || Done || !Ready || Seconds(Started) < 5. || Seconds(ItemStarted) < StageDelay())
      return {};
    const auto *actor = World.GetControlledCreature();
    if (!actor)
      throw std::runtime_error("Natural worn capture has no controlled actor");
    const auto &armor = actor->GetInventory().GetEquippedArmor(0);
    if (armor.empty || armor.broken ||
        armor.Id != (RequireNaturalLegacyWorn ? "qa_legacy_leather_head" : "leather_head") || armor.instanceId == 0)
      throw std::runtime_error("Natural worn capture lost the actual head armor instance");
    auto audit = std::make_unique<NaturalWornBodyFieldAudit>();
    audit->Actor = actor->GetId();
    audit->ArmorInstance = armor.instanceId;
    audit->CaptureSequence = RenderFrameSequence + 1;
    audit->LegacyProfile = RequireNaturalLegacyWorn;
    return audit;
  }
  void RecordNaturalWornBodyAudit(const NaturalWornBodyFieldAudit &audit)
  {
    using Json = nlohmann::json;
    const Json identity{{"actor_id", audit.Actor}, {"armor_instance", audit.ArmorInstance},
                        {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
                        {"capture_sequence", audit.CaptureSequence}};
    const auto vec3 = [](const glm::vec3 &v) { return Json{v.x, v.y, v.z}; };
    const auto vec2 = [](const glm::vec2 &v) { return Json{v.x, v.y}; };
    const auto &worn = audit.Worn;
    const auto &torso = audit.Torso;
    const auto &outline = audit.Outline;
    Require(audit.LegacyProfile || (worn.Request && worn.Admissions == 1 && worn.Flushes == 1 && worn.DrawCount == 2 &&
                worn.Issues.Draws.size() == 2 && worn.HatPrepared && !worn.OwnSamplePositionPresent &&
                audit.WornRangeEnd == audit.ActorRangeEnd && audit.WornRangeEnd - audit.WornRangeFirst == 1),
            "one naturally equipped authored request issues both modern helmet primitives in the actor range");
    const auto &legacy = audit.LegacyWorn;
    Require(!audit.LegacyProfile || (legacy.Admissions == 1 && legacy.AttachmentCount == 2 &&
                legacy.Stamps == 8 && legacy.DrawCount == 8 && legacy.DefaultWear && legacy.QueueKeysQualified &&
                audit.WornRangeEnd == audit.ActorRangeEnd && audit.WornRangeEnd - audit.WornRangeFirst == 8),
            "one ordinary legacy head item retains both default attachments and all eight actual indexed issues");
    Require(torso.Mesh && torso.Admissions == 1 && torso.Issue.Issues == 1 && torso.Bone == "body" &&
                torso.CubeIndex == 0 && torso.QueueIndex >= audit.ActorRangeFirst && torso.QueueIndex < audit.WornRangeFirst,
            "one actual ordinary body/0 torso issues in the same rigid prefix");
    auto joined = RecordLegacyActorOcclusion(identity, audit.BodyPrefix, audit.ActorRangeFirst,
        audit.WornRangeFirst,
        audit.LegacyProfile ? "natural-legacy-worn-body.depth-f32" : "natural-worn-body.depth-f32",
        audit.LegacyProfile ? "natural-legacy-worn-body-depth-refusal.json" : "natural-worn-body-depth-refusal.json",
        audit.LegacyProfile ? "natural-legacy-worn-body-depth-refusal.v1" : "natural-worn-body-depth-refusal.v1");
    const auto &carrier = audit.Carrier;
    joined.update({{"creature_generation", audit.CreatureGeneration}, {"sample_requests", carrier.Requests},
                   {"observer_inline_bytes", sizeof(audit)},
                   {"actor_range", {audit.ActorRangeFirst, audit.ActorRangeEnd}},
                   {"worn_range", {audit.WornRangeFirst, audit.WornRangeEnd}},
                   {"body_origin", vec3(carrier.BodyOrigin)}, {"body_size", vec3(carrier.BodySize)},
                   {"body_center", vec3(carrier.BodyCenter)}, {"rounded_cell_solid", carrier.RoundedCellSolid},
                   {"sample", NaturalCarrierSample(carrier.Cell, carrier.Physical, carrier.Sample)},
                   {"presentation", {{"before", vec2(carrier.Before)}, {"target", vec2(carrier.Target)},
                                     {"eased", vec2(carrier.Eased)}, {"seeded_before", carrier.SeededBefore}, {"dt", carrier.Dt}}},
                   {"environment", {{"day_night_factor", carrier.DayNightFactor}, {"moon_night_factor", carrier.MoonNightFactor},
                                    {"weather_sky_attenuation", carrier.WeatherSkyAttenuation},
                                    {"precipitation_intensity", carrier.PrecipitationIntensity}, {"min_ambient", carrier.MinAmbient},
                                    {"distance_fog", carrier.DistanceFog}, {"fog_color", vec3(carrier.FogColor)}}}});
    Require(outline.Passes == 1 && outline.WorldEpoch == audit.WorldEpoch &&
                outline.FrameEpoch == audit.FrameEpoch && outline.IssueCount <= outline.Issues.size(),
            "selection outline pass belongs to the same natural actor frame");
    Require(outline.BreakTarget == outline.BreakInReach &&
                outline.PlaceTarget == (outline.HasPlaceCell && outline.HoldingBlock) &&
                outline.HaloDraws == 2u * outline.BreakTarget + outline.PlaceTarget,
            "outline uses reachable targets and a placement halo only with a block in hand");
    auto selection = identity;
    selection.update({{"passes", outline.Passes}, {"observer_inline_bytes", sizeof(outline)},
                      {"break_target", outline.BreakTarget},
                      {"break_in_reach", outline.BreakInReach},
                      {"has_place_cell", outline.HasPlaceCell},
                      {"holding_block", outline.HoldingBlock},
                      {"halo_draws", outline.HaloDraws},
                      {"place_target", outline.PlaceTarget}, {"issue_count", outline.IssueCount},
                      {"source_vertex_array", outline.SourceVertexArray},
                      {"source_element_buffer", outline.SourceElementBuffer}});
    auto positions = Json::array();
    for (size_t i = 0; i + 2 < outline.Positions.size(); i += 3)
      positions.push_back({outline.Positions[i], outline.Positions[i + 1], outline.Positions[i + 2]});
    selection["positions"] = std::move(positions);
    selection["indices"] = Json::array();
    for (const auto index : outline.Indices)
      selection["indices"].push_back(index);
    selection["issues"] = Json::array();
    for (size_t i = 0; i < outline.IssueCount; ++i)
    {
      const auto &issue = outline.Issues[i];
      Require(issue.Issues == 1 && issue.BeforeBody && issue.UniformsPresent,
              "actual selection line issue precedes the observed actor body");
      selection["issues"].push_back(
          {{"order", issue.Order}, {"issues", issue.Issues}, {"break_target", issue.BreakTarget},
           {"cell", {issue.Cell.x, issue.Cell.y, issue.Cell.z}}, {"block", issue.Block},
           {"low", vec3(issue.Low)}, {"high", vec3(issue.High)},
           {"submitted_mvp", MatrixJson(issue.SubmittedMvp)}, {"bound_mvp", MatrixJson(issue.BoundMvp)},
           {"submitted_color", {issue.SubmittedColor.r, issue.SubmittedColor.g, issue.SubmittedColor.b, issue.SubmittedColor.a}},
           {"bound_color", {issue.BoundColor.r, issue.BoundColor.g, issue.BoundColor.b, issue.BoundColor.a}},
           {"program", issue.Program}, {"vertex_array", issue.VertexArray},
           {"element_buffer", issue.ElementBuffer}, {"draw_mode", issue.DrawMode},
           {"index_count", issue.IndexCount}, {"line_width", issue.LineWidth},
           {"depth_test", issue.DepthTest}, {"depth_write", issue.DepthWrite}, {"depth_func", issue.DepthFunc},
           {"uniforms_present", issue.UniformsPresent}, {"before_body", issue.BeforeBody}});
    }
    joined["selection_outline"] = std::move(selection);
    if (audit.LegacyProfile)
    {
      auto attachments = Json::array();
      for (const auto &attachment : legacy.Attachments)
        attachments.push_back({{"bone", attachment.Bone}, {"world", MatrixJson(attachment.World)},
                               {"model", MatrixJson(attachment.Model)}});
      auto primitives = Json::array();
      for (const auto &primitive : legacy.Primitives)
      {
        const auto &draw = primitive.Issue;
        Require(draw.Mesh && primitive.TextureStem && primitive.FileTexture && primitive.AliasedOwner &&
                    draw.Issues == 1 && draw.UniformsPresent,
                "legacy worn indexed issue retains its mesh owner and real source texture");
        auto row = identity;
        row.update({{"kind", "skeletal_mesh"}, {"attachment", primitive.Attachment},
                    {"source_primitive", primitive.SourcePrimitive}, {"queue_index", primitive.QueueIndex},
                    {"texture_stem", *primitive.TextureStem}, {"file_texture", primitive.FileTexture},
                    {"aliased_owner", primitive.AliasedOwner}, {"texture_profile", NaturalTextureJson(primitive.Texture)},
                    {"stamped_sky_block", vec2(primitive.StampedLight)}, {"stamped_fog", primitive.StampedFog},
                    {"issues", draw.Issues}, {"mesh_hash", draw.MeshHash}, {"index_count", draw.IndexCount},
                    {"program", draw.Program}, {"texture", draw.Texture}, {"submitted_texture", draw.SubmittedTexture},
                    {"submitted_mvp", MatrixJson(draw.SubmittedMvp)}, {"bound_mvp", MatrixJson(draw.Mvp)},
                    {"uniforms_present", draw.UniformsPresent}, {"uniform_sky_block", vec2(draw.Light)},
                    {"uniform_lit_enabled", draw.LitEnabled},
                    {"uniform_tint", {draw.Tint.r, draw.Tint.g, draw.Tint.b, draw.Tint.a}},
                    {"uniform_fog_factor", draw.FogFactor}, {"uniform_fog_enabled", draw.FogEnabled},
                    {"uniform_fog_color", vec3(draw.FogColor)}, {"uniform_env_min_ambient", draw.EnvMinAmbient},
                    {"uniform_env_day_factor", draw.EnvDayFactor}, {"uniform_env_night_factor", draw.EnvNightFactor},
                    {"uniform_env_sky_light_scale", draw.EnvSkyLightScale},
                    {"depth_func", primitive.DepthFunc}, {"depth_test", primitive.DepthTest},
                    {"depth_write", primitive.DepthWrite}, {"face_cull", primitive.FaceCull}});
        row["positions"] = Json::array();
        row["uvs"] = Json::array();
        const auto &vertices = draw.Mesh->interleavedPosUv;
        Require(vertices.size() % 5 == 0, "legacy position/UV stride matches the submitted indexed mesh");
        for (size_t i = 0; i < vertices.size(); i += 5)
        {
          row["positions"].push_back({vertices[i], vertices[i + 1], vertices[i + 2]});
          row["uvs"].push_back({vertices[i + 3], vertices[i + 4]});
        }
        row["indices"] = draw.Mesh->indices;
        primitives.push_back(std::move(row));
      }
      joined["legacy_worn"] = {{"item_id", "qa_legacy_leather_head"}, {"armor_slot", 0},
          {"admissions", legacy.Admissions}, {"attachment_count", legacy.AttachmentCount},
          {"stamps", legacy.Stamps}, {"draw_count", legacy.DrawCount},
          {"model_path", legacy.Path.generic_string()}, {"view_projection", MatrixJson(legacy.ViewProjection)},
          {"fit", MatrixJson(legacy.Fit)}, {"wear_local", MatrixJson(legacy.WearLocal)},
          {"source_low", vec3(legacy.SourceLow)}, {"source_high", vec3(legacy.SourceHigh)},
          {"default_wear", legacy.DefaultWear}, {"queue_keys_qualified", legacy.QueueKeysQualified},
          {"own_sample_position_present", false}, {"attachments", std::move(attachments)},
          {"primitives", std::move(primitives)}};
    }
    else
    {
      auto material = Json::array();
      for (const auto &draw : worn.Issues.Draws)
        material.push_back({{"primitive", draw.Primitive}, {"node", draw.Node}, {"material", draw.Material},
                            {"index_count", draw.Indices}, {"program", draw.Program}, {"texture", draw.Texture},
                            {"uniforms_present", draw.UniformsPresent}, {"model", MatrixJson(draw.Model)},
                            {"mvp", MatrixJson(draw.Mvp)}, {"camera", vec3(draw.Camera)},
                            {"light_direction", vec3(draw.LightDirection)}, {"fog_color", vec3(draw.FogColor)},
                            {"emissive", vec3(draw.Emissive)}, {"color", {draw.Color.r, draw.Color.g, draw.Color.b, draw.Color.a}},
                            {"uniform_gain", draw.UniformGain}, {"ambient", draw.Ambient}, {"fog", draw.Fog},
                            {"metallic", draw.Metallic}, {"roughness", draw.Roughness}, {"inspection_mode", draw.InspectionMode},
                            {"albedo_unit", draw.AlbedoUnit}, {"active_texture_unit", draw.ActiveTextureUnit}});
      joined["worn"] = {{"item_id", "leather_head"}, {"armor_slot", 0}, {"admissions", worn.Admissions},
                       {"queue_index", audit.WornRangeFirst}, {"flushes", worn.Flushes}, {"draw_count", worn.DrawCount},
                       {"model_path", worn.Path.generic_string()}, {"view_projection", MatrixJson(worn.ViewProjection)},
                       {"hat_world", MatrixJson(worn.HatWorld)}, {"hat_low", vec3(worn.HatLow)}, {"hat_high", vec3(worn.HatHigh)},
                       {"request_model", MatrixJson(worn.Request->Model)}, {"request_mvp", MatrixJson(worn.SubmittedMvp)},
                       {"stamped_sky_block", vec2(worn.StampedLight)}, {"stamped_fog", worn.StampedFog},
                       {"own_sample_position_present", worn.OwnSamplePositionPresent},
                       {"texture_profile", NaturalTextureJson(worn.Texture)}, {"primitives", std::move(material)}};
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      const unsigned texture = worn.Issues.Draws.front().Texture;
      Require(worn.Texture.Observed && texture != 0 && texture == worn.Issues.Draws.back().Texture,
              "both held-out helmet primitives actually bind one genuine atlas");
      auto atlas = ReadNaturalWornAtlas(texture, Path.parent_path());
      atlas.update(identity);
      if (atlas.at("accepted") != true)
      {
        (void)WriteExclusiveFpDepthJson(Path.parent_path() / "natural-worn-atlas-refusal.json", atlas);
        Require(false, "actual worn atlas mip capture or texture/PACK state restoration failed");
      }
      joined["worn"]["atlas_readback"] = std::move(atlas);
#endif
    }
    auto uvs = Json::array();
    const auto &vertices = torso.Mesh->interleavedPosUv;
    for (size_t i = 0; i + 4 < vertices.size(); i += 5)
      uvs.push_back({vertices[i + 3], vertices[i + 4]});
    const auto &draw = torso.Issue;
    joined["torso"] = {{"bone", torso.Bone}, {"cube", torso.CubeIndex}, {"queue_index", torso.QueueIndex},
                      {"geometry_file", torso.GeometryFile}, {"geometry_id", torso.GeometryId},
                      {"appearance_key", torso.AppearanceKey}, {"effective_skin", torso.EffectiveSkin},
                      {"texture_key", torso.TextureKey}, {"texture_path", torso.TexturePath.generic_string()},
                      {"resolved_texture_id", torso.ResolvedTextureId}, {"body_world", MatrixJson(torso.BodyWorld)},
                      {"uvs", std::move(uvs)}, {"texture_profile", NaturalTextureJson(torso.Texture)},
                      {"material", {{"issues", draw.Issues}, {"index_count", draw.IndexCount}, {"mesh_hash", draw.MeshHash},
                                    {"program", draw.Program}, {"texture", draw.Texture}, {"submitted_texture", draw.SubmittedTexture},
                                    {"uniforms_present", draw.UniformsPresent}, {"submitted_mvp", MatrixJson(draw.SubmittedMvp)},
                                    {"bound_mvp", MatrixJson(draw.Mvp)}, {"uniform_sky_block", vec2(draw.Light)},
                                    {"uniform_lit_enabled", draw.LitEnabled}, {"uniform_tint", {draw.Tint.r, draw.Tint.g, draw.Tint.b, draw.Tint.a}},
                                    {"uniform_fog_factor", draw.FogFactor}, {"uniform_fog_enabled", draw.FogEnabled},
                                    {"uniform_fog_color", vec3(draw.FogColor)}, {"uniform_env_min_ambient", draw.EnvMinAmbient},
                                    {"uniform_env_day_factor", draw.EnvDayFactor}, {"uniform_env_night_factor", draw.EnvNightFactor},
                                    {"uniform_env_sky_light_scale", draw.EnvSkyLightScale}}}};
    PendingNaturalWorn = std::move(joined);
  }

  void RecordLegacyHeldCarrierAudit(const LegacyHeldCarrierDrawAudit &audit)
  {
    const auto &sample = audit.Sample;
    const auto vec3 = [](const glm::vec3 &v) { return nlohmann::json{v.x, v.y, v.z}; };
    const auto vec2 = [](const glm::vec2 &v) { return nlohmann::json{v.x, v.y}; };
    auto primitives = nlohmann::json::array();
    for (size_t i = 0; i < audit.Primitives.size(); ++i)
    {
      const auto &draw = audit.Primitives[i];
      primitives.push_back(
          {{"actor_id", audit.Actor}, {"item_instance", audit.ItemInstance},
           {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
           {"queue_index", audit.HeldRangeFirst + i}, {"mesh_hash", draw.MeshHash},
           {"index_count", draw.IndexCount}, {"issues", draw.Issues},
           {"submitted_mvp", MatrixJson(draw.SubmittedMvp)}, {"bound_mvp", MatrixJson(draw.Mvp)},
           {"program", draw.Program}, {"texture", draw.Texture},
           {"submitted_texture", draw.SubmittedTexture}, {"uniforms_present", draw.UniformsPresent},
           {"stamped_sky_block", vec2(audit.StampedLights[i])},
           {"stamped_fog", audit.StampedFog[i]}, {"uniform_sky_block", vec2(draw.Light)},
           {"uniform_lit_enabled", draw.LitEnabled},
           {"uniform_tint", {draw.Tint.r, draw.Tint.g, draw.Tint.b, draw.Tint.a}},
           {"uniform_fog_factor", draw.FogFactor}, {"uniform_fog_enabled", draw.FogEnabled},
           {"uniform_fog_color", vec3(draw.FogColor)}, {"uniform_env_min_ambient", draw.EnvMinAmbient},
           {"uniform_env_day_factor", draw.EnvDayFactor}, {"uniform_env_night_factor", draw.EnvNightFactor},
           {"uniform_env_sky_light_scale", draw.EnvSkyLightScale}});
    }
    PendingLegacyHeldCarrier =
        {{"audit_sequence", audit.AuditSequence}, {"actor_id", audit.Actor},
         {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
         {"creature_generation", audit.CreatureGeneration}, {"cache_draw_frame", audit.CacheFrame},
         {"item_instance", audit.ItemInstance}, {"item_id", "raw_meat"}, {"hand", "right"},
         {"model_path", audit.ModelPath.generic_string()}, {"observer_inline_bytes", sizeof(audit)},
         {"sample_requests", audit.SampleRequests}, {"held_submissions", audit.Submissions},
         {"stamps", audit.Stamps}, {"actor_range", {audit.ActorRangeFirst, audit.ActorRangeEnd}},
         {"held_range", {audit.HeldRangeFirst, audit.HeldRangeEnd}},
         {"body_origin", vec3(audit.BodyOrigin)}, {"body_size", vec3(audit.BodySize)},
         {"body_center", vec3(audit.BodyCenter)}, {"rounded_cell_solid", audit.RoundedCellSolid},
         {"framebuffer_srgb", audit.FramebufferSrgb},
         {"sample", {{"cell", {audit.Cell.x, audit.Cell.y, audit.Cell.z}},
                     {"physical", audit.Physical}, {"ready", sample.IsReady()},
                     {"state", static_cast<int>(sample.state)},
                     {"packed", sample.packed ? nlohmann::json(int(*sample.packed)) : nlohmann::json{}},
                     {"field_incarnation", sample.field_incarnation},
                     {"field_revision", sample.field_revision}}},
         {"presentation", {{"before", vec2(audit.Before)}, {"target", vec2(audit.Target)},
                           {"eased", vec2(audit.Eased)}, {"seeded_before", audit.SeededBefore}, {"dt", audit.Dt}}},
         {"environment", {{"day_night_factor", audit.DayNightFactor}, {"moon_night_factor", audit.MoonNightFactor},
                          {"weather_sky_attenuation", audit.WeatherSkyAttenuation},
                          {"precipitation_intensity", audit.PrecipitationIntensity}, {"min_ambient", audit.MinAmbient},
                          {"distance_fog", audit.DistanceFog}, {"fog_color", vec3(audit.FogColor)}}},
         {"primitives", std::move(primitives)}};
    if (audit.Occlusion)
      PendingLegacyHeldCarrier["occlusion"] = RecordLegacyHeldCarrierOcclusion(audit);
  }
  void RecordLegacyLooseAudit(const LegacyLooseItemDrawAudit &audit)
  {
    const auto &sample = audit.Sample;
    auto primitives = nlohmann::json::array();
    for (const auto &draw : audit.Primitives)
    {
      primitives.push_back(
          {{"body_id", audit.BodyId}, {"item_instance", audit.ItemInstance},
           {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
           {"program", draw.Program}, {"texture", draw.Texture},
           {"mesh_hash", draw.MeshHash}, {"index_count", draw.IndexCount},
           {"mvp", MatrixJson(draw.Mvp)}, {"issues", draw.Issues},
           {"uniforms_present", draw.UniformsPresent},
           {"bound_mvp_matches", draw.Mvp == draw.SubmittedMvp},
           {"bound_texture_matches", draw.Texture == draw.SubmittedTexture},
           {"uniform_sky_block", {draw.Light.x, draw.Light.y}},
           {"uniform_lit_enabled", draw.LitEnabled},
           {"uniform_tint", {draw.Tint.r, draw.Tint.g, draw.Tint.b, draw.Tint.a}},
           {"uniform_fog_factor", draw.FogFactor}, {"uniform_fog_enabled", draw.FogEnabled},
           {"uniform_fog_color", {draw.FogColor.r, draw.FogColor.g, draw.FogColor.b}},
           {"uniform_env_min_ambient", draw.EnvMinAmbient},
           {"uniform_env_day_factor", draw.EnvDayFactor},
           {"uniform_env_night_factor", draw.EnvNightFactor},
           {"uniform_env_sky_light_scale", draw.EnvSkyLightScale}});
    }
    PendingLegacyLoose =
        {{"audit_sequence", RenderFrameSequence + 1},
         {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
         {"body_id", audit.BodyId}, {"item_instance", audit.ItemInstance},
         {"item_id", audit.ItemId}, {"on_support", audit.OnSupport},
         {"uncarried", audit.Admissions > 0},
         {"body_position", {audit.Position.x, audit.Position.y, audit.Position.z}},
         {"admissions", audit.Admissions}, {"sample_requests", audit.SampleRequests},
         {"rounded_cell_solid", audit.RoundedCellSolid},
         {"framebuffer_srgb", audit.FramebufferSrgb},
         {"light_sample",
          {{"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
           {"cell", {audit.Cell.x, audit.Cell.y, audit.Cell.z}},
           {"physical", audit.Physical},
           {"ready", sample.IsReady()}, {"state", static_cast<int>(sample.state)},
           {"packed", sample.packed ? nlohmann::json(int(*sample.packed))
                                    : nlohmann::json{}},
           {"sky", sample.packed ? nlohmann::json(UnpackSky(*sample.packed))
                                 : nlohmann::json{}},
           {"block_light", sample.packed ? nlohmann::json(UnpackBlock(*sample.packed))
                                         : nlohmann::json{}},
           {"field_incarnation", sample.field_incarnation},
           {"field_revision", sample.field_revision}}},
         {"environment",
          {{"day_night_factor", audit.DayNightFactor},
           {"moon_night_factor", audit.MoonNightFactor},
           {"weather_sky_attenuation", audit.WeatherSkyAttenuation},
           {"precipitation_intensity", audit.PrecipitationIntensity},
           {"min_ambient", audit.MinAmbient}}},
         {"render_inputs", {{"distance_fog", audit.DistanceFog},
                            {"fog_color", {audit.FogColor.r, audit.FogColor.g, audit.FogColor.b}}}},
         {"primitives", std::move(primitives)}};
  }
  void RecordWorldCarry(UWorld &world)
  {
    FpWorldArms = true;
    FpItems = nlohmann::json::array();
    FpRightGap = FpLeftGap = 1e9f;
    const auto contacts = TpContacts(world);
    FpContacts = contacts.size() ==
                 size_t(world.GetControlledCreature()->CarryHandCount);
    const auto camera = world.GetCurrentUserCamera();
    const auto vp = camera->GetProjection() * camera->GetViewMatrix();
    for (const auto &contact : contacts)
    {
      const auto p = contact.at("palm").get<std::array<float, 3>>();
      const auto t = contact.at("target").get<std::array<float, 3>>();
      const auto pc = vp * glm::vec4(p[0], p[1], p[2], 1);
      const auto tc = vp * glm::vec4(t[0], t[1], t[2], 1);
      if (pc.w <= .001f || tc.w <= .001f)
        continue;
      const float gap =
          glm::distance(glm::vec2(pc) / pc.w, glm::vec2(tc) / tc.w);
      (contact.at("hand") == "rightItem" ? FpRightGap : FpLeftGap) = gap;
    }
  }
  void PrepareFpAudit(FpViewmodelDrawAudit &audit)
  {
    if (Done || (!ModernFpTool && !ModernFpOcclusion))
      return;
    if (ModernFpOcclusion)
    {
      auto &owner = *ModernFpOcclusion;
      if (owner.Started || !Ready || Seconds(Started) < 5. ||
          Seconds(ItemStarted) < StageDelay())
        return;
      owner.Started = true;
      owner.Audit.ArmMaterial = owner.Material.get();
      owner.Audit.DepthOwner = this;
      owner.Audit.RecordDepth = [](void *context, FpToolDepthStage stage)
      {
        static_cast<UItemWorldVisualQa *>(context)->RecordFpToolDepth(stage);
      };
      audit.ToolOcclusion = &owner.Audit;
      audit.HeldBlock = owner.Block.get();
      audit.Procedural = owner.Procedural.get();
    }
    if (!ModernFpTool)
      return;
    ModernFpTool->Draws.clear();
    ModernFpTool->MatchingRequests = 0;
    ModernFpTool->ModelPath.clear();
    audit.MainHandField = ModernFpTool.get();
  }

  void RecordFpAudit(const FpViewmodelDrawParams &params,
                     const FpViewmodelDrawAudit &audit)
  {
    FpWorldArms = false;
    FpRightGap = FpLeftGap = 1e9f;
    FpContacts = params.HasCarryContacts;
    FpItems = nlohmann::json::array();
    for (const auto &item : audit.Items)
    {
      float gap = 1e9f;
      for (const auto &arm : audit.Arms)
        if (arm.Left == item.Left)
        {
          const auto palm = arm.RootMvp * glm::vec4(arm.PalmLocal, 1);
          if (palm.w > 0 && item.GripClip.w > 0)
            gap = glm::length(glm::vec3(palm) / palm.w -
                              glm::vec3(item.GripClip) / item.GripClip.w);
        }
      FpItems.push_back(
          {{"id", item.Id},
           {"left", item.Left},
           {"model_world", MatrixJson(item.ModelWorld)},
           {"grip_ndc_gap", gap},
           {"view_forward",
            {audit.ViewForward.x, audit.ViewForward.y, audit.ViewForward.z}},
           {"bow_charge", item.Inputs.BowCharge},
           {"use_phase", item.Inputs.UsePhase},
           {"contents_units", item.Inputs.ContentsUnits},
           {"has_water", item.Inputs.HasWater},
           {"has_ammo", item.Inputs.HasAmmo},
           {"visible_primitives", item.VisiblePrimitives}});
    }
    if (RequireLegacyFp)
      RecordLegacyFpAudit(params, audit);
    if (ModernFpTool)
      RecordModernFpToolAudit(params, audit);
    if (audit.HeldBlock)
      RecordFpHeldBlockAudit(params, audit);
    if (audit.Procedural)
      RecordFpProceduralAudit(params, audit);
    for (const auto &arm : audit.Arms)
    {
      const auto clip = arm.RootMvp * glm::vec4(arm.PalmLocal, 1);
      if (clip.w <= .001f)
        continue;
      const auto target = arm.Left ? params.CarryLeftNdc : params.CarryRightNdc;
      const float gap = glm::distance(glm::vec2(clip) / clip.w, target);
      (arm.Left ? FpLeftGap : FpRightGap) = gap;
    }
  }
  void RecordFramebufferProfile(const char *phase, int renderWidth = 0,
                                 int renderHeight = 0) const
  {
#if defined(__ANDROID__)
    (void)phase;
    (void)renderWidth;
    (void)renderHeight;
#else
    int clientWidth = 0, clientHeight = 0, framebufferWidth = 0, framebufferHeight = 0;
    float scaleX = 0.f, scaleY = 0.f;
    GLint viewport[4]{}, drawFramebuffer = 0;
    auto *window = glfwGetCurrentContext();
    if (window)
    {
      glfwGetWindowSize(window, &clientWidth, &clientHeight);
      glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
      glfwGetWindowContentScale(window, &scaleX, &scaleY);
      glGetIntegerv(GL_VIEWPORT, viewport);
      glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    }
    const nlohmann::json row{
        {"schema", "world-item-framebuffer-profile.v1"}, {"phase", phase},
        {"capture_sequence", RenderFrameSequence},
        {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
        {"context_available", window != nullptr},
        {"requested_client", {Request.at("width"), Request.at("height")}},
        {"actual_client", {clientWidth, clientHeight}},
        {"actual_framebuffer", {framebufferWidth, framebufferHeight}},
        {"render_extent_available", renderWidth > 0 && renderHeight > 0},
        {"render_extent", {renderWidth, renderHeight}},
        {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
        {"draw_framebuffer", drawFramebuffer}, {"content_scale", {scaleX, scaleY}},
        {"scope", "Fresh current-context measurements; resize-request precedes the next render."}};
    std::ofstream output(Path.parent_path() / (std::string("framebuffer-") + phase + ".json"));
    output << row.dump(2) << '\n';
#endif
  }
  bool Capture(UWorld &world, UApplication &app, int width, int height)
  {
    const auto captureSequence = ++RenderFrameSequence;
    auto legacyFp = std::exchange(PendingLegacyFp, nlohmann::json{});
    auto legacyLoose = std::exchange(PendingLegacyLoose, nlohmann::json{});
    auto legacyHeldCarrier = std::exchange(PendingLegacyHeldCarrier, nlohmann::json{});
    auto naturalWorn = std::exchange(PendingNaturalWorn, nlohmann::json{});
    auto legacyPhysicalCargo = std::exchange(PendingLegacyPhysicalCargo, nlohmann::json{});
    auto modernFpTool = std::exchange(PendingModernFpTool, nlohmann::json{});
    auto fpHeldBlock = std::exchange(PendingFpHeldBlock, nlohmann::json{});
    auto fpProcedural = std::exchange(PendingFpProcedural, nlohmann::json{});
    auto skinnedRat = std::exchange(PendingSkinnedRat, nlohmann::json{});
    auto rigidWalker = std::exchange(PendingRigidWalker, nlohmann::json{});
    if (Done || (!Ready && !(Interaction == "utility" && Stage > 0)) ||
        UtilityPending || Seconds(Started) < 5. ||
        Seconds(ItemStarted) < StageDelay())
      return Done;
    if ((RequireNaturalWorn || RequireNaturalLegacyWorn) && naturalWorn.is_null())
      return false;
    if (RequireLegacyPhysicalCargo && Stage < 4)
    {
      AdvanceInteraction(world, app);
      return false;
    }
    if (RequireLegacyPhysicalCargo && !legacyPhysicalCargo.contains("occlusion"))
      return false;
    // Eligibility can change between the start of world Paint and this GUI
    // capture. Wait for the eligible Paint itself in the opt-in mode.
    if (RequireLegacyHeldCarrierOcclusion && !legacyHeldCarrier.contains("occlusion"))
      return false;
    if (ModernFpOcclusion && !ModernFpOcclusion->Started)
      return false;
    if (SkinnedRat && !SkinnedRat->Started)
      return false;
    if (RigidWalker && !RigidWalker->Started)
      return false;
    if (width != Request.at("width") || height != Request.at("height"))
    {
      RecordFramebufferProfile("capture-mismatch", width, height);
      throw std::runtime_error("Unexpected world capture framebuffer size: requested=" +
          std::to_string(Request.at("width").get<int>()) + "x" +
          std::to_string(Request.at("height").get<int>()) + " rendered=" +
          std::to_string(width) + "x" + std::to_string(height) +
          "; current GLFW/framebuffer/viewport/DPI values in framebuffer-capture-mismatch.json");
    }
    const auto name =
        Ids[Index] + (Interaction.empty() ? "" : "-" + StageName()) + ".png";

    std::vector<unsigned char> pixels(size_t(width) * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (int y = 0; y < height / 2; ++y)
      std::swap_ranges(pixels.begin() + size_t(y) * width * 4,
                       pixels.begin() + size_t(y + 1) * width * 4,
                       pixels.begin() + size_t(height - 1 - y) * width * 4);
    if (!stbi_write_png((Path.parent_path() / name).string().c_str(), width,
                        height, 4, pixels.data(), width * 4))
      throw std::runtime_error("Cannot write world item capture");
    auto *actor = world.GetControlledCreature();
    const auto *active = Request.value("hand", "right") == "left"
                             ? &actor->GetInventory().GetEquippedOffhand()
                             : actor->GetInventory().GetActiveEntryRef();
    glm::mat4 handFrame(1);
    glm::vec3 handLow, handHigh;
    const std::string handName =
        Request.value("hand", "right") == "left" ? "leftItem" : "rightItem";
    auto *visual = actor->GetVisual();
    const bool hasPalm =
        visual && visual->GetWorldBoneTransform(handName, handFrame) &&
        visual->GetBoneLocalBounds(handName, handLow, handHigh);
    const auto palm =
        hasPalm ? glm::vec3(
                      handFrame *
                      glm::vec4(CreaturePalmGripPosition(handLow, handHigh), 1))
                : glm::vec3(0);
    const auto &env = world.GetEnvironmentState();
    const auto cell = WorldPosToBlock(actor->GetEyePosition());
    const auto coord = UChunkManager::WorldToChunk(cell);
    const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const int light =
        chunk ? int(chunk->GetLightPackedLocal(cell - coord * CHUNK_SIZE)) : -1;

    const auto bodies = UWorldItemSystem::Instance().GetItems();
    const auto matchingBody =
        std::find_if(bodies.begin(), bodies.end(),
                    [&](const auto &body)
                    {
                      return Subject == "creature"
                                 ? body.creatureId == CargoCreature
                                 : body.id == BodyId &&
                                       body.stack.Id == Ids[Index] &&
                                       body.stack.count == 1;
                    });
    const bool bodyPresent = matchingBody != bodies.end();
    Report["frames"].push_back(
        {{"id", Ids[Index]},
         {"file", name},
         {"time", env.TimeOfDayNormalized},
         {"day_factor", env.DayNightFactor},
         {"eye_light_packed", light},
         {"active_item", active ? active->Id : std::string{}},
         {"subject", Subject},
         {"creature_id", CargoCreature},
         {"physical_bodies", UWorldItemSystem::Instance().Count()},
         {"matching_body", bodyPresent},
         {"stage", Interaction.empty() ? "static" : StageName()},
         {"carry_hands", actor->CarryHandCount},
         {"throw_charge", actor->ThrowCharge},
         {"bow_charge", actor->BowCharge},
         {"use_phase", actor->ActiveItemUsePhase()},
         {"active_count", active ? active->count : 0},
         {"wear", active ? active->wear : 0},
         {"contents_units", active ? active->contentsUnits : 0},
         {"camera_front",
          {world.GetCurrentUserCamera()->GetFront().x,
           world.GetCurrentUserCamera()->GetFront().y,
           world.GetCurrentUserCamera()->GetFront().z}},
         {"has_wield_palm", hasPalm},
         {"wield_palm", {palm.x, palm.y, palm.z}},
         {"fp_items", FpItems},
         {"world_items", WorldItems},
         {"fp_contacts", FpContacts},
         {"fp_arm_backend", FpWorldArms ? "world_skeleton" : "viewmodel"},
         {"right_palm_ndc_gap", FpRightGap},
         {"left_palm_ndc_gap", FpLeftGap},
         {"tp_contacts", TpContacts(world)}});
    auto &frame = Report["frames"].back();
    if (!PinActor)
      frame["positions"] = Positions(*actor, *world.GetCurrentUserCamera());
    if (RequireLegacyFp)
    {
      frame["capture_sequence"] = captureSequence;
      frame["legacy_fp"] = std::move(legacyFp);
      ValidateLegacyFpCapture(frame, active);
    }
    if (ModernFpTool)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["active_item_instance"] = active ? active->instanceId : 0;
      frame["modern_fp_tool"] = std::move(modernFpTool);
      ValidateModernFpToolCapture(frame);
    }
    if (ModernFpOcclusion && ModernFpOcclusion->Block)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["active_item_instance"] = active ? active->instanceId : 0;
      frame["fp_held_block"] = std::move(fpHeldBlock);
      Require(frame["fp_held_block"].is_object() && active && !active->empty &&
                  active->kind == InventoryEntryKind::Block && active->Id == "stone" &&
                  frame["fp_held_block"].at("item_instance") == active->instanceId &&
                  frame["fp_held_block"].at("capture_sequence") == captureSequence &&
                  frame["fp_held_block"].at("streaming_frame_epoch") == world.GetStreamingFrameEpoch(),
              "actual held block evidence belongs to this frame and inventory instance");
    }
    if (ModernFpOcclusion && ModernFpOcclusion->Procedural)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["active_item_instance"] = active ? active->instanceId : 0;
      frame["fp_procedural"] = std::move(fpProcedural);
      Require(frame["fp_procedural"].is_object() && active && !active->empty &&
                  active->kind == InventoryEntryKind::Item && active->Id == "wood_pickaxe" &&
                  frame["fp_procedural"].at("item_instance") == active->instanceId &&
                  frame["fp_procedural"].at("capture_sequence") == captureSequence &&
                  frame["fp_procedural"].at("streaming_frame_epoch") == world.GetStreamingFrameEpoch(),
              "actual procedural evidence belongs to this frame and inventory instance");
    }
    if (SkinnedRat)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["creature_generation"] = world.GetCreatureGeneration();
      frame["skinned_rat"] = std::move(skinnedRat);
      Require(frame["skinned_rat"].is_object() && frame["skinned_rat"].at("actor_id") == CargoCreature &&
                  frame["skinned_rat"].at("capture_sequence") == captureSequence &&
                  frame["skinned_rat"].at("world_epoch") == frame["world_epoch"] &&
                  frame["skinned_rat"].at("streaming_frame_epoch") == frame["streaming_frame_epoch"] &&
                  frame["skinned_rat"].at("creature_generation") == frame["creature_generation"],
              "skinned rat observation belongs to this actual creature generation and frame");
    }
    if (RigidWalker)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["creature_generation"] = world.GetCreatureGeneration();
      frame["rigid_walker"] = std::move(rigidWalker);
      Require(frame["rigid_walker"].is_object() && frame["rigid_walker"].at("actor_id") == CargoCreature &&
                  frame["rigid_walker"].at("capture_sequence") == captureSequence &&
                  frame["rigid_walker"].at("world_epoch") == frame["world_epoch"] &&
                  frame["rigid_walker"].at("streaming_frame_epoch") == frame["streaming_frame_epoch"] &&
                  frame["rigid_walker"].at("creature_generation") == frame["creature_generation"],
              "rigid walker observation belongs to this actual creature generation and frame");
    }
    if (ObserveLegacyLoose)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["body_id"] = BodyId;
      frame["item_instance"] = bodyPresent ? matchingBody->stack.instanceId : 0;
      frame["legacy_loose"] = std::move(legacyLoose);
      if (RequireLegacyLoose)
        ValidateLegacyLooseCapture(frame);
    }
    if (RequireLegacyHeldCarrier)
    {
      const auto size = actor->GetBounds().currentSizeBlocks;
      const auto center = actor->GetBodyOrigin() + glm::vec3(0.f, size.y * .5f, 0.f);
      auto cell = WorldPosToBlock(center);
      const auto &blocks = world.GetBlockWorld();
      const bool solid = world.GetBlockRegistry().BlocksMovement(blocks.GetBlock(cell));
      if (solid)
        ++cell.y;
      const bool physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
      const auto sample = blocks.SampleSceneLight(
          cell, physical ? SceneLightPolicy::Physical : SceneLightPolicy::Flat);
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["creature_generation"] = world.GetCreatureGeneration();
      frame["actor_id"] = actor->GetId();
      frame["active_item_instance"] = active ? active->instanceId : 0;
      frame["carrier_field"] = {{"body_size", {size.x, size.y, size.z}},
                                {"rounded_cell_solid", solid}, {"cell", {cell.x, cell.y, cell.z}},
                                {"physical", physical}, {"ready", sample.IsReady()},
                                {"state", static_cast<int>(sample.state)},
                                {"packed", sample.packed ? nlohmann::json(int(*sample.packed))
                                                         : nlohmann::json{}},
                                {"field_incarnation", sample.field_incarnation},
                                {"field_revision", sample.field_revision}};
      frame["legacy_held_carrier"] = std::move(legacyHeldCarrier);
      ValidateLegacyHeldCarrierCapture(frame);
    }
    if (RequireLegacyPhysicalCargo)
    {
      frame["capture_sequence"] = captureSequence;
      frame["world_epoch"] = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame["streaming_frame_epoch"] = world.GetStreamingFrameEpoch();
      frame["creature_generation"] = world.GetCreatureGeneration();
      frame["actor_id"] = actor->GetId();
      frame["legacy_physical_cargo"] = std::move(legacyPhysicalCargo);
      Require(bodyPresent && matchingBody->carrierId == actor->GetId() &&
                  matchingBody->stack.instanceId == Original.instanceId && actor->CarryHandCount == 1 &&
                  FpWorldArms && !matchingBody->flying && actor->ThrowCharge == 0.f,
              "ordinary grabbed stage keeps the finite physical body and actual world carry arm route");
      const auto body = matchingBody->position;
      auto cell = WorldPosToBlock(body);
      const auto &blocks = world.GetBlockWorld();
      const bool solid = world.GetBlockRegistry().BlocksMovement(blocks.GetBlock(cell));
      if (solid)
        ++cell.y;
      const bool physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
      const auto sample = blocks.SampleSceneLight(
          cell, physical ? SceneLightPolicy::Physical : SceneLightPolicy::Flat);
      frame["body_id"] = matchingBody->id;
      frame["item_instance"] = matchingBody->stack.instanceId;
      frame["carrier_id"] = matchingBody->carrierId;
      const auto camera = world.GetCurrentUserCamera();
      const auto *definition = world.GetItemDefinitionStorage()->Get(Ids[Index]);
      const auto *paths = IUPlatformPaths::TryGet();
      Require(camera && camera->GetPerspective() == CameraPerspective::FirstPerson && definition && paths,
              "same ordinary first-person camera and selected item definition are present");
      const auto size = matchingBody->physical.size;
      frame["physical_size"] = {size.x, size.y, size.z};
      frame["ground_scale"] = definition->Visual.GroundScale;
      frame["model_path"] = (paths->AssetRoot() / definition->ModelPath).generic_string();
      frame["view_projection"] = MatrixJson(camera->GetProjection() * camera->GetViewMatrix());
      frame["cargo_field"] = {{"body_position", {body.x, body.y, body.z}},
                              {"rounded_cell_solid", solid}, {"cell", {cell.x, cell.y, cell.z}},
                              {"physical", physical}, {"ready", sample.IsReady()},
                              {"state", static_cast<int>(sample.state)},
                              {"packed", sample.packed ? nlohmann::json(int(*sample.packed)) : nlohmann::json{}},
                              {"field_incarnation", sample.field_incarnation},
                              {"field_revision", sample.field_revision}};
      ValidateLegacyPhysicalCargoCapture(frame);
    }
    if (RequireNaturalWorn || RequireNaturalLegacyWorn)
      JoinNaturalWornCapture(frame, std::move(naturalWorn), *actor, active, captureSequence);
    if (!RequireLegacyHeldCarrier && Request.value("perspective", "first") != "first" && Subject == "item" &&
        active && !active->empty && active->kind == InventoryEntryKind::Item &&
        actor->CarryHandCount == 0)
    {
      bool drawn = false;
      for (const auto &item : WorldItems)
        drawn =
            drawn || (std::filesystem::path(item.at("path").get<std::string>())
                              .parent_path()
                              .filename() == active->Id &&
                      item.at("visible_primitives").get<size_t>() > 0);
      Require(drawn, "actual world TP draw contains the active item resource");
    }
    if (Subject == "creature")
      ValidateCreature(world);
    else if (Interaction == "utility")
      ValidateUtility(world);
    else if (Interaction == "use")
      ValidateUse(world);
    else if (!Interaction.empty() && !RequireLegacyPhysicalCargo)
      ValidateInteraction(world);
    if (!Interaction.empty() && !RequireLegacyPhysicalCargo && AdvanceInteraction(world, app))
      return false;
    ++Index;
    if (Index == Ids.size())
    {
      Done = true;
      if (UtilityCatalog)
      {
        world.GetBlockRegistry().GetDefinitionsShared()->ReplaceAll(
            UtilityCatalog->ById, UtilityCatalog->NameToId);
        Report["qa_material_override_restored"] =
            UtilityMaterial == BLOCK_AIR ||
            world.GetBlockRegistry().IsFlammable(UtilityMaterial) ==
                UtilityCatalog->ById.at(UtilityMaterial).Physics.Flammable;
      }
      Report["passed"] = Report.value("qa_material_override_restored", true);
      std::ofstream(Path) << Report.dump(2) << '\n';
    }
    else
      SetItem(world);
    return Done;
  }

private:
  static nlohmann::json NaturalCarrierSample(glm::ivec3 cell, bool physical, const SceneLightSample &sample)
  {
    return {{"cell", {cell.x, cell.y, cell.z}}, {"physical", physical}, {"ready", sample.IsReady()},
            {"state", static_cast<int>(sample.state)}, {"packed", sample.packed ? nlohmann::json(int(*sample.packed)) : nlohmann::json{}},
            {"field_incarnation", sample.field_incarnation}, {"field_revision", sample.field_revision}};
  }

  static nlohmann::json NaturalTextureJson(const NaturalActorTextureAudit &texture)
  {
    return {{"width", texture.Width}, {"height", texture.Height}, {"internal_format", texture.InternalFormat},
            {"red_bits", texture.RedBits}, {"green_bits", texture.GreenBits}, {"blue_bits", texture.BlueBits},
            {"alpha_bits", texture.AlphaBits}, {"red_type", texture.RedType}, {"min_filter", texture.MinFilter},
            {"mag_filter", texture.MagFilter}, {"wrap_s", texture.WrapS}, {"wrap_t", texture.WrapT},
            {"base_level", texture.BaseLevel}, {"max_level", texture.MaxLevel}, {"sampler_binding", texture.SamplerBinding},
            {"active_unit", texture.ActiveUnit}, {"framebuffer_srgb", texture.FramebufferSrgb}, {"observed", texture.Observed}};
  }

  void JoinNaturalWornCapture(nlohmann::json &frame, nlohmann::json audit,
                              const UCreature &actor, const InventoryEntryRef *active, uint64_t sequence)
  {
    const auto &armor = actor.GetInventory().GetEquippedArmor(0);
    const auto size = actor.GetBounds().currentSizeBlocks;
    auto cell = WorldPosToBlock(actor.GetBodyOrigin() + glm::vec3(0.f, size.y * .5f, 0.f));
    const auto &blocks = World.GetBlockWorld();
    const bool solid = World.GetBlockRegistry().BlocksMovement(blocks.GetBlock(cell));
    if (solid)
      ++cell.y;
    const bool physical = World.GetLightingPipeline().GetMode() != LightingMode::Flat;
    const auto sample = blocks.SampleSceneLight(cell, physical ? SceneLightPolicy::Physical : SceneLightPolicy::Flat);
    frame["capture_sequence"] = sequence;
    frame["world_epoch"] = World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    frame["streaming_frame_epoch"] = World.GetStreamingFrameEpoch();
    frame["creature_generation"] = World.GetCreatureGeneration();
    frame["actor_id"] = actor.GetId();
    frame["armor_slot"] = 0;
    frame["armor_id"] = armor.Id;
    frame["armor_instance"] = armor.instanceId;
    frame["carrier_field"] = NaturalCarrierSample(cell, physical, sample);
    frame["carrier_field"].update({{"body_size", {size.x, size.y, size.z}}, {"rounded_cell_solid", solid}});
    const auto camera = World.GetCurrentUserCamera();
    frame["camera_view"] = MatrixJson(camera->GetViewMatrix());
    frame["camera_projection"] = MatrixJson(camera->GetProjection());
    const auto cameraPosition = camera->GetRenderPosition();
    frame["render_camera_position"] = {cameraPosition.x, cameraPosition.y, cameraPosition.z};
    const char *jointKey = RequireNaturalLegacyWorn ? "natural_legacy_worn" : "natural_worn_body";
    frame[jointKey] = std::move(audit);
    const auto &joint = frame.at(jointKey);
    Require(!armor.empty && !armor.broken &&
                armor.Id == (RequireNaturalLegacyWorn ? "qa_legacy_leather_head" : "leather_head") &&
                armor.instanceId == Original.instanceId &&
                (!active || active->empty) && frame.at("carry_hands") == 0 && frame.at("physical_bodies") == 0,
            "pure natural head armor remains in the assigned instance without world or held items");
    bool sameIdentity = true;
    for (const char *key : {"actor_id", "armor_instance", "world_epoch", "streaming_frame_epoch", "capture_sequence", "creature_generation"})
      sameIdentity = sameIdentity && joint.at(key) == frame.at(key);
    Require(sameIdentity, "ordinary torso, worn item and capture retain the same actor/frame identity");
    Require(joint.at("sample_requests") == 1 && sample.IsReady() && physical && sample.state == SceneLightState::Computed &&
                sample.field_incarnation > 0 && sample.field_revision > 0,
            "ordinary creature samples one certified current physical field");
    bool sameField = true;
    for (const char *key : {"cell", "physical", "ready", "state", "packed", "field_incarnation", "field_revision"})
      sameField = sameField && joint.at("sample").at(key) == frame.at("carrier_field").at(key);
    Require(sameField, "the actual carrier sample stays current at capture");
  }
  struct NativeFpToolOcclusion
  {
    FpToolOcclusionAudit Audit;
    std::unique_ptr<FpArmMaterialAudit> Material;
    std::unique_ptr<FpHeldBlockAudit> Block;
    std::unique_ptr<FpProceduralHeldAudit> Procedural;
    std::vector<float> Pixels;
    nlohmann::json Stages = nlohmann::json::array();
    nlohmann::json Rgba, Atlas;
    bool Started{false};
  };

  using Clock = std::chrono::steady_clock;
  static nlohmann::json Positions(const UCreature &actor, const UCamera &camera)
  {
    const auto body = actor.GetBodyOrigin();
    const auto eye = actor.GetEyePosition();
    const auto view = camera.GetPosition();
    return {{"body_origin", {body.x, body.y, body.z}},
            {"eye_position", {eye.x, eye.y, eye.z}},
            {"camera_position", {view.x, view.y, view.z}}};
  }

  nlohmann::json FpLightInputs(const FpViewmodelDrawParams &params) const
  {
    const auto *actor = World.GetControlledCreature();
    const auto camera = World.GetCurrentUserCamera();
    const auto cell = WorldPosToBlock(actor->GetEyePosition());
    const auto policy = World.GetLightingPipeline().GetMode() == LightingMode::Flat
                            ? SceneLightPolicy::Flat
                            : SceneLightPolicy::Physical;
    // Observe the same certified inputs without refreshing or requesting work.
    const auto sample = World.GetBlockWorld().SampleSceneLight(cell, policy);
    const auto &env = World.GetEnvironmentState();
    return
        {{"audit_sequence", RenderFrameSequence + 1},
         {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
         {"actor_id", params.ActorId},
         {"positions", Positions(*actor, *camera)},
         {"item_light_intensity", params.ItemLightIntensity},
         {"light_sample",
          {{"cell", {cell.x, cell.y, cell.z}},
           {"physical", policy == SceneLightPolicy::Physical},
           {"state", static_cast<int>(sample.state)}, {"ready", sample.IsReady()},
           {"packed", sample.packed ? nlohmann::json(int(*sample.packed))
                                    : nlohmann::json{}},
           {"sky", sample.packed ? nlohmann::json(UnpackSky(*sample.packed))
                                 : nlohmann::json{}},
           {"block_light", sample.packed ? nlohmann::json(UnpackBlock(*sample.packed))
                                         : nlohmann::json{}},
           {"field_incarnation", sample.field_incarnation},
           {"field_revision", sample.field_revision}}},
         {"environment",
          {{"day_night_factor", env.DayNightFactor},
           {"moon_night_factor", env.MoonNightFactor},
           {"weather_sky_attenuation", env.WeatherSkyAttenuation},
           {"precipitation_intensity", env.PrecipitationIntensity},
           {"min_ambient", World.GetLightingSettings().MinAmbient}}}};
  }

  void RecordLegacyFpAudit(const FpViewmodelDrawParams &params,
                           const FpViewmodelDrawAudit &audit)
  {
    auto primitives = nlohmann::json::array();
    for (const auto &item : audit.LegacyItems)
    {
      const GLint location =
          item.Program && glIsProgram(item.Program)
              ? glGetUniformLocation(item.Program, "uLightIntensity")
              : -1;
      GLfloat intensity = 0.f;
      if (location >= 0)
        glGetUniformfv(item.Program, location, &intensity);
      primitives.push_back(
          {{"id", item.Id}, {"left", item.Left}, {"mvp", MatrixJson(item.Mvp)},
           {"mesh_hash", item.MeshHash}, {"index_count", item.IndexCount},
           {"program", item.Program}, {"texture", item.Texture},
           {"world_lighting", item.WorldLighting}, {"uniform_location", location},
           {"uniform_light_intensity", location >= 0 ? nlohmann::json(intensity)
                                                      : nlohmann::json{}}});
    }
    PendingLegacyFp = FpLightInputs(params);
    PendingLegacyFp["world_lighting"] = params.LightLegacyWorldItem;
    PendingLegacyFp["primitives"] = std::move(primitives);
#ifdef GL_FRAMEBUFFER_SRGB
    PendingLegacyFp["framebuffer_srgb"] =
        glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
#endif
  }

  nlohmann::json RecordLegacyHeldCarrierOcclusion(const LegacyHeldCarrierDrawAudit &audit)
  {
    const nlohmann::json identity{{"actor_id", audit.Actor}, {"item_instance", audit.ItemInstance},
                                 {"world_epoch", audit.WorldEpoch}, {"streaming_frame_epoch", audit.FrameEpoch},
                                 {"capture_sequence", audit.AuditSequence}};
    return RecordLegacyActorOcclusion(identity, *audit.Occlusion, audit.ActorRangeFirst, audit.HeldRangeFirst,
                                      "tp-held-carrier.depth-f32", "tp-held-carrier-depth-refusal.json",
                                      "tp-held-carrier-depth-refusal.v1", audit.ExpectedInstance == audit.ItemInstance);
  }

  nlohmann::json RecordLegacyActorOcclusion(const nlohmann::json &identity,
      const LegacyHeldCarrierOcclusionAudit &bodyAudit, size_t bodyFirst, size_t bodyEnd,
      const char *depthFile, const char *refusalFile, const char *refusalSchema, bool selected = true)
  {
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    (void)identity;
    (void)bodyAudit;
    (void)bodyFirst;
    (void)bodyEnd;
    (void)depthFile;
    (void)refusalFile;
    (void)refusalSchema;
    (void)selected;
    throw std::runtime_error("Legacy actor occlusion requires desktop OpenGL");
#else
    constexpr int width = 1600, height = 900;
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    const unsigned endianProbe = 1;
    if (*reinterpret_cast<const unsigned char *>(&endianProbe) != 1)
      throw std::runtime_error("Legacy held carrier depth capture requires little-endian float storage");

    using Json = nlohmann::json;
    auto report = identity;
    const auto refuse = [&](const char *reason)
    {
      report["schema"] = refusalSchema;
      report["reason"] = reason;
      if (!WriteExclusiveFpDepthJson(Path.parent_path() / refusalFile, report))
        throw std::runtime_error("Cannot write held carrier occlusion refusal receipt");
      throw std::runtime_error(std::string("Legacy held carrier occlusion refused: ") + reason);
    };
    report["body_range"] = {bodyFirst, bodyEnd};
    report["body"] = Json::array();
    if (bodyAudit.Refusal)
      refuse(bodyAudit.Refusal);
    if (!selected || bodyEnd <= bodyFirst || bodyAudit.Body.size() != bodyEnd - bodyFirst ||
        identity.at("world_epoch") != World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch() ||
        identity.at("streaming_frame_epoch") != World.GetStreamingFrameEpoch() ||
        identity.at("capture_sequence") != RenderFrameSequence + 1)
      refuse("no complete rigid carrier prefix issued for this frame and item");

    for (const auto &draw : bodyAudit.Body)
    {
      auto row = identity;
      row.update({{"queue_index", draw.QueueIndex}, {"kind", draw.Mesh ? "skeletal_mesh" : "textured_part"},
                  {"mesh_hash", draw.MeshHash}, {"index_count", draw.IndexCount},
                  {"submitted_mvp", MatrixJson(draw.SubmittedMvp)}, {"bound_mvp", MatrixJson(draw.BoundMvp)},
                  {"program", draw.Program}, {"texture", draw.Texture}, {"submitted_texture", draw.SubmittedTexture},
                  {"issues", draw.Issues}, {"uniforms_present", draw.UniformsPresent},
                  {"depth_test", draw.DepthTest}, {"depth_write", draw.DepthWrite}, {"depth_func", draw.DepthFunc},
                  {"face_cull", draw.FaceCull}, {"cull_face_mode", draw.CullFaceMode}, {"front_face", draw.FrontFace}});
      if (draw.Issues != 1 || !draw.UniformsPresent || !draw.DepthTest || !draw.DepthWrite ||
          (draw.DepthFunc != GL_LESS && draw.DepthFunc != GL_LEQUAL) || draw.Program == 0 ||
          draw.Texture == 0 || draw.Texture != draw.SubmittedTexture)
      {
        report["refused_body_issue"] = std::move(row);
        refuse("body issue, uniform, texture or depth state could not be qualified");
      }
      auto positions = Json::array();
      for (size_t i = 0; i < draw.VertexCount; ++i)
      {
        const float *xyz = draw.Positions + i * draw.PositionStride;
        if (!std::isfinite(xyz[0]) || !std::isfinite(xyz[1]) || !std::isfinite(xyz[2]))
          refuse("nonfinite rigid body source position");
        positions.push_back({xyz[0], xyz[1], xyz[2]});
      }
      auto indices = Json::array();
      for (size_t i = 0; i < draw.IndexCount; ++i)
      {
        if (draw.Indices[i] >= draw.VertexCount)
          refuse("rigid body source index exceeds the submitted vertices");
        indices.push_back(draw.Indices[i]);
      }
      row["positions"] = std::move(positions);
      row["indices"] = std::move(indices);
      report["body"].push_back(std::move(row));
    }

    const auto prior = ReadFpDepthGlErrors();
    GLint viewport[4]{}, drawFbo = -1, readFbo = -1, profileMask = 0;
    GLint depthBits = 0, componentType = 0, samples = -1, sampleBuffers = -1;
    GLfloat depthRange[2]{}, clearDepth = 0.f;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profileMask);
    if (drawFbo == 0)
    {
      glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH,
                                            GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits);
      glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH,
                                            GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
    }
    glGetIntegerv(GL_SAMPLES, &samples);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
    glGetFloatv(GL_DEPTH_RANGE, depthRange);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
    const auto profileErrors = ReadFpDepthGlErrors();
    const bool core = (profileMask & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    auto depth = identity;
    depth.update({{"stage", "post-world-pre-gui"}, {"framebuffer", drawFbo}, {"read_framebuffer", readFbo},
                  {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
                  {"context_profile_mask", profileMask}, {"context_core", core},
                  {"depth_bits", depthBits}, {"component_type", componentType},
                  {"samples", samples}, {"sample_buffers", sampleBuffers},
                  {"depth_range", {depthRange[0], depthRange[1]}}, {"clear_depth", clearDepth},
                  {"gl_errors", {{"prior", FpDepthErrorsJson(prior)}, {"profile", FpDepthErrorsJson(profileErrors)}}}});
    if (!prior.Clear() || !profileErrors.Clear() || drawFbo != 0 || readFbo != 0 || !core ||
        viewport[0] != 0 || viewport[1] != 0 || viewport[2] != width || viewport[3] != height ||
        depthBits != 24 || componentType != GL_UNSIGNED_NORMALIZED || samples != 0 || sampleBuffers != 0 ||
        depthRange[0] != 0.f || depthRange[1] != 1.f || clearDepth != 1.f)
    {
      report["depth"] = std::move(depth);
      refuse("post-world framebuffer is not the clean default unsampled D24 profile");
    }

    std::vector<float> pixels(size_t(width) * height, std::numeric_limits<float>::quiet_NaN());
    const auto readback = ReadFpToolDepth(0, 0, 0, width, height, pixels.data());
    depth["readback"] = FpDepthReadbackJson(readback);
    if (!readback.Prior.Clear() || !readback.Accepted() ||
        !std::all_of(pixels.begin(), pixels.end(), [](float v) { return std::isfinite(v) && v >= 0.f && v <= 1.f; }))
    {
      report["depth"] = std::move(depth);
      refuse("world depth readback, state restoration or client payload could not be qualified");
    }

    const auto outputPath = Path.parent_path() / depthFile;
#if defined(_WIN32)
    auto *file = _wfopen(outputPath.c_str(), L"wbx");
#else
    auto *file = std::fopen(outputPath.c_str(), "wbx");
#endif
    if (!file)
      refuse("cannot open a fresh world depth payload");
    const auto written = std::fwrite(pixels.data(), sizeof(float), pixels.size(), file);
    const auto closed = std::fclose(file);
    if (written != pixels.size() || closed != 0)
      refuse("cannot write the complete world depth payload");
    depth.update({{"file", depthFile}, {"format", "f32-le-bottom-up"},
                  {"bytes", pixels.size() * sizeof(float)}, {"float_bytes", sizeof(float)}});
    report["depth"] = std::move(depth);
    return report;
#endif
  }

  void RecordFpToolDepth(FpToolDepthStage stage)
  {
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    (void)stage;
    throw std::runtime_error("FP tool depth capture requires the desktop framebuffer profile");
#else
    constexpr int width = 1600, height = 900;
    static_assert(sizeof(float) == 4);
    auto &owner = *ModernFpOcclusion;
    const bool beforeTool = stage == FpToolDepthStage::RightArm;
    if (owner.Stages.size() != (beforeTool ? 0u : 1u))
      throw std::runtime_error("FP tool depth stages arrived out of order");
    const auto readErrors = []
    {
      auto errors = nlohmann::json::array();
      for (unsigned i = 0; i < 16; ++i)
      {
        const auto error = glGetError();
        if (error == GL_NO_ERROR)
          break;
        errors.push_back(error);
      }
      return errors;
    };
    nlohmann::json errors = {{"prior", readErrors()}};
    GLint viewport[4]{}, drawFramebuffer = -1, readFramebuffer = -1, profileMask = 0,
          depthFunction = 0, depthBits = 0, componentType = 0,
          samples = 0, sampleBuffers = 0;
    GLfloat depthRange[2]{}, clear = 0.f;
    GLboolean writeDepth = GL_FALSE;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    errors["viewport_and_fbos"] = readErrors();
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profileMask);
    errors["context_profile"] = readErrors();
    const bool core = (profileMask & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    const auto attachment = drawFramebuffer == 0 ? GL_DEPTH : GL_DEPTH_ATTACHMENT;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment,
                                          GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits);
    errors["depth_bits"] = readErrors();
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment,
                                          GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
    errors["component_type"] = readErrors();
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunction);
    glGetIntegerv(GL_SAMPLES, &samples);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
    glGetFloatv(GL_DEPTH_RANGE, depthRange);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &writeDepth);
    const bool depthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    const bool cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
    const bool stencil = glIsEnabled(GL_STENCIL_TEST) == GL_TRUE;
    const bool depthClamp = glIsEnabled(GL_DEPTH_CLAMP) == GL_TRUE;
    const bool polygonOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL) == GL_TRUE;
    errors["depth_and_raster_state"] = readErrors();
    GLint polygon[2]{-1, -1};
    glGetIntegerv(GL_POLYGON_MODE, polygon);
    errors["polygon_mode"] = readErrors();

    nlohmann::json profile{
        {"stage", beforeTool ? "right-arm" : "full-viewmodel"},
        {"framebuffer", drawFramebuffer}, {"read_framebuffer", readFramebuffer},
        {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
        {"context_profile_mask", profileMask}, {"context_core", core},
        {"capture_sequence", RenderFrameSequence + 1},
        {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
        {"depth_bits", depthBits}, {"component_type", componentType},
        {"samples", samples}, {"sample_buffers", sampleBuffers},
        {"depth_range", {depthRange[0], depthRange[1]}}, {"clear_depth", clear},
        {"depth_func", depthFunction}, {"depth_test", depthTest},
        {"depth_write", writeDepth == GL_TRUE}, {"face_cull", cull},
        {"scissor", scissor}, {"stencil", stencil}, {"depth_clamp", depthClamp},
        {"polygon_offset", polygonOffset}, {"polygon_mode", polygon[0]},
        {"polygon_mode_raw_slots", {polygon[0], polygon[1]}},
        {"gl_errors", std::move(errors)}, {"arm_issue_count", owner.Audit.Arms.size()}};

    auto failed = nlohmann::json::array();
    const auto requireProfile = [&failed](bool supported, const char *name)
    {
      if (!supported)
        failed.push_back(name);
    };
    requireProfile(core, "context_core");
    requireProfile(viewport[0] == 0 && viewport[1] == 0 &&
                       viewport[2] == width && viewport[3] == height, "viewport");
    requireProfile(drawFramebuffer == 0, "framebuffer");
    requireProfile(readFramebuffer == 0, "read_framebuffer");
    requireProfile(depthBits == 24, "depth_bits");
    requireProfile(componentType == GL_UNSIGNED_NORMALIZED, "component_type");
    requireProfile(samples == 0, "samples");
    requireProfile(sampleBuffers == 0, "sample_buffers");
    requireProfile(depthRange[0] == 0.f && depthRange[1] == 1.f, "depth_range");
    requireProfile(clear == 1.f, "clear_depth");
    requireProfile(depthFunction == GL_LESS, "depth_func");
    requireProfile(depthTest, "depth_test");
    requireProfile(writeDepth == GL_TRUE, "depth_write");
    requireProfile(!cull, "face_cull");
    requireProfile(!scissor, "scissor");
    requireProfile(!stencil, "stencil");
    requireProfile(!depthClamp, "depth_clamp");
    requireProfile(!polygonOffset, "polygon_offset");
    // A core profile uses one mode for both faces. Keep untouched storage
    // distinguishable from a second value actually written by the driver.
    requireProfile(polygon[0] == GL_FILL, "polygon_mode");
    const auto &queryErrors = profile.at("gl_errors");
    requireProfile(queryErrors.at("prior").size() < 16, "prior_error_census_limit");
    for (auto it = queryErrors.begin(); it != queryErrors.end(); ++it)
      if (it.key() != "prior" && !it.value().empty())
        failed.push_back("query:" + it.key());
    if (!failed.empty())
    {
      const auto *actor = World.GetControlledCreature();
      const auto *item = actor ? actor->GetInventory().GetActiveEntryRef() : nullptr;
      const nlohmann::json report{
          {"schema", "fp-tool-depth-profile-refusal.v1"}, {"profile", profile},
          {"failed_conditions", std::move(failed)}, {"world_epoch",
           World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()},
          {"actor_id", actor ? actor->GetId() : 0},
          {"item_id", item && !item->empty ? item->Id : std::string{}},
          {"item_instance", item && !item->empty ? item->instanceId : 0},
          {"observed_arm_prefix", FpToolOcclusionJson(owner.Audit)}};
      const auto path = Path.parent_path() / "fp-depth-profile-refusal.json";
      if (!WriteExclusiveFpDepthJson(path, report))
        throw std::runtime_error("Unsupported FP tool depth framebuffer profile and cannot write refusal receipt");
      throw std::runtime_error("Unsupported FP tool depth framebuffer profile; see fp-depth-profile-refusal.json");
    }

    auto &pixels = owner.Pixels;
    pixels.resize(size_t(width) * height);
    std::fill(pixels.begin(), pixels.end(), std::numeric_limits<float>::quiet_NaN());
    const auto readback = ReadFpToolDepth(static_cast<GLuint>(drawFramebuffer),
                                          0, 0, width, height, pixels.data());
    const bool finite = std::all_of(pixels.begin(), pixels.end(), [](float value)
    {
      return std::isfinite(value) && value >= 0.f && value <= 1.f;
    });
    profile["readback_state"] = FpDepthReadbackJson(readback);
    if (!readback.Accepted() || !finite)
    {
      const nlohmann::json report{{"schema", "fp-tool-depth-readback-refusal.v1"},
                                   {"profile", std::move(profile)},
                                   {"client_payload_valid", finite},
                                   {"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()}};
      if (!WriteExclusiveFpDepthJson(Path.parent_path() / "fp-depth-readback-refusal.json", report))
        throw std::runtime_error("FP tool depth readback refused and cannot write refusal receipt");
      throw std::runtime_error("FP tool depth readback refused; see fp-depth-readback-refusal.json");
    }

    const char *name = beforeTool ? "fp-right-arm.depth-f32" : "fp-full.depth-f32";
    const auto bytes = pixels.size() * sizeof(float);
    const auto outputPath = Path.parent_path() / name;
    if (std::filesystem::exists(outputPath))
      throw std::runtime_error("FP tool depth output already exists");
    std::ofstream output(outputPath, std::ios::binary);
    output.write(reinterpret_cast<const char *>(pixels.data()), static_cast<std::streamsize>(bytes));
    output.close();
    if (!output)
      throw std::runtime_error("Cannot write FP tool depth evidence");
    NameStorageEnvelope storage;
    const auto request = NameStorageBufferRequest(pixels.capacity(), sizeof(float), storage);
    profile.update({{"file", name}, {"format", "f32-le-bottom-up"}, {"bytes", bytes},
                    {"payload_capacity", pixels.capacity()}, {"float_bytes", sizeof(float)},
                    {"vector_inline_bytes", sizeof(pixels)}, {"requested_buffer_bytes", request}});
    owner.Stages.push_back(std::move(profile));
    if (!beforeTool)
    {
      if (owner.Material)
        RecordFpArmMaterialPixels();
      if (owner.Block)
        RecordFpTexturedHeldPixels(*owner.Block, "fp-block", ".atlas-level0.rgba8");
      if (owner.Procedural)
        RecordFpTexturedHeldPixels(owner.Procedural->Draw, "fp-procedural", ".texture-level0.rgba8");
      std::vector<float>{}.swap(pixels);
    }
#endif
  }

  static nlohmann::json FpTexturedIssueJson(const FpArmMaterialIssue &draw)
  {
    return {
          {"arm_issue_index", draw.ArmIssueIndex},
          {"source_uv", draw.SourceUv},
          {"source_indices", draw.SourceIndices},
          {"primitive_mode", draw.PrimitiveMode},
          {"index_type", draw.IndexType},
          {"vao", draw.Vao},
          {"position_buffer", draw.PositionBuffer},
          {"uv_buffer", draw.UvBuffer},
          {"element_buffer", draw.ElementBuffer},
          {"position_type", draw.PositionType},
          {"position_size", draw.PositionSize},
          {"position_stride", draw.PositionStride},
          {"uv_type", draw.UvType},
          {"uv_size", draw.UvSize},
          {"uv_stride", draw.UvStride},
          {"position_offset", draw.PositionOffset},
          {"uv_offset", draw.UvOffset},
          {"position_enabled", draw.PositionEnabled},
          {"position_normalized", draw.PositionNormalized},
          {"position_integer", draw.PositionInteger},
          {"uv_enabled", draw.UvEnabled},
          {"uv_normalized", draw.UvNormalized},
          {"uv_integer", draw.UvInteger},
          {"program", draw.Program},
          {"texture", draw.Texture},
          {"active_texture", draw.ActiveTexture},
          {"sampler_binding", draw.SamplerBinding},
          {"sampler_location", draw.SamplerLocation},
          {"sampler_value", draw.SamplerValue},
          {"light_location", draw.LightLocation},
          {"anim_frame_location", draw.AnimFrameLocation},
          {"anim_frame_count_location", draw.AnimFrameCountLocation},
          {"anim_frame_value", draw.AnimFrameValue},
          {"anim_frame_count_value", draw.AnimFrameCountValue},
          {"light_intensity", draw.LightIntensity},
          {"linked", draw.Linked},
          {"texture_width", draw.TextureWidth},
          {"texture_height", draw.TextureHeight},
          {"internal_format", draw.InternalFormat},
          {"red_type", draw.RedType},
          {"color_bits", draw.ColorBits},
          {"min_filter", draw.MinFilter},
          {"mag_filter", draw.MagFilter},
          {"wrap_s", draw.WrapS},
          {"wrap_t", draw.WrapT},
          {"base_level", draw.BaseLevel},
          {"max_level", draw.MaxLevel},
          {"depth_test", draw.DepthTest},
          {"depth_write", draw.DepthWrite},
          {"cull", draw.Cull},
          {"blend", draw.Blend},
          {"depth_func", draw.DepthFunc},
          {"blend_src_rgb", draw.BlendSrcRgb},
          {"blend_dst_rgb", draw.BlendDstRgb},
          {"blend_src_alpha", draw.BlendSrcAlpha},
          {"blend_dst_alpha", draw.BlendDstAlpha},
          {"blend_equation_rgb", draw.BlendEquationRgb},
          {"blend_equation_alpha", draw.BlendEquationAlpha},
          {"color_write", draw.ColorWrite},
          {"framebuffer_srgb", draw.FramebufferSrgb}};
  }

  nlohmann::json FpArmMaterialJson() const
  {
    const auto &owner = *ModernFpOcclusion;
    const auto &material = *owner.Material;
    const auto *actor = World.GetControlledCreature();
    const auto *item = actor ? actor->GetInventory().GetActiveEntryRef() : nullptr;
    auto issues = nlohmann::json::array();
    for (size_t i = 0; i < std::min(material.IssueCount, material.Issues.size()); ++i)
    {
      const auto &draw = material.Issues[i];
      issues.push_back(FpTexturedIssueJson(draw));
    }
    return {{"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()},
            {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
            {"capture_sequence", RenderFrameSequence + 1}, {"actor_id", actor ? actor->GetId() : 0},
            {"item_instance", item && !item->empty ? item->instanceId : 0},
            {"light_world_arms", material.WorldRequested}, {"world_program_ready", material.WorldProgramReady},
            {"expected_program", material.ExpectedProgram}, {"unlit_program", material.UnlitProgram},
            {"requested_intensity", material.RequestedIntensity}, {"skin_texture", material.SkinTexture},
            {"skin_texture_key", material.SkinKey}, {"skin_source_candidate_path", material.SkinSourceCandidatePath},
            {"issue_count", material.IssueCount}, {"overflow", material.Overflow}, {"unsupported", material.Unsupported},
            {"observer_inline_bytes", sizeof(material)}, {"issues", std::move(issues)},
            {"rgba", owner.Rgba}, {"atlas_readback", owner.Atlas}};
  }

  void RecordFpArmMaterialPixels()
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    constexpr int width = 1600, height = 900, atlasWidth = 256, atlasHeight = 256;
    auto &owner = *ModernFpOcclusion;
    const auto &material = *owner.Material;
    Require(material.WorldRequested && material.WorldProgramReady && material.IssueCount == 3 &&
                !material.Overflow && !material.Unsupported && material.SkinTexture != 0,
            "three ordinary authored right-arm issues use the gameplay world-light program");
    Require(owner.Pixels.size() == size_t(width) * height,
            "FP material reuses the admitted full D24 scratch storage");
    const size_t capacity = owner.Pixels.size() * sizeof(float);
    auto *storage = owner.Pixels.data();
    const auto *actor = World.GetControlledCreature();
    const auto *item = actor ? actor->GetInventory().GetActiveEntryRef() : nullptr;
    const nlohmann::json identity{
        {"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()},
        {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
        {"capture_sequence", RenderFrameSequence + 1}, {"actor_id", actor ? actor->GetId() : 0},
        {"item_instance", item && !item->empty ? item->instanceId : 0}};
    GLint viewport[4]{}, drawFramebuffer = -1, readFramebuffer = -1;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    Require(drawFramebuffer == 0 && readFramebuffer == 0 && viewport[0] == 0 && viewport[1] == 0 &&
                viewport[2] == width && viewport[3] == height,
            "pre-GUI FP arm color uses the already admitted native framebuffer");
    const auto rgba = ReadFpArmRgba(0, width, height, storage, capacity);
    owner.Rgba = identity;
    owner.Rgba.update({{"file", "fp-arm.pre-gui.rgba8"}, {"format", "rgba8-bottom-up"},
                       {"width", width}, {"height", height}, {"bytes", size_t(width) * height * 4},
                       {"viewport", {viewport[0],viewport[1],viewport[2],viewport[3]}},
                       {"framebuffer", drawFramebuffer}, {"read_framebuffer", readFramebuffer},
                       {"readback", FpArmTransferJson(rgba)}});
    if (!rgba.Accepted())
    {
      (void)WriteExclusiveFpDepthJson(Path.parent_path() / "fp-arm-rgba-refusal.json", owner.Rgba);
      throw std::runtime_error("FP arm pre-GUI RGBA transfer or state restoration refused");
    }
    Require(WriteExclusiveFpArmBytes(Path.parent_path() / "fp-arm.pre-gui.rgba8", storage,
                                    size_t(width) * height * 4), "write fresh complete pre-GUI FP arm RGBA");
    for (const auto &issue : material.Issues)
      Require(issue.Texture == material.SkinTexture && issue.TextureWidth == atlasWidth &&
                  issue.TextureHeight == atlasHeight, "every right-arm issue binds the pinned skin extent");
    const auto atlas = ReadFpArmAtlas(material.SkinTexture, atlasWidth, atlasHeight, storage, capacity);
    owner.Atlas = identity;
    owner.Atlas.update({{"file", "fp-arm.skin-level0.rgba8"}, {"format", "rgba8"},
                        {"width", atlasWidth}, {"height", atlasHeight},
                        {"bytes", size_t(atlasWidth) * atlasHeight * 4}, {"texture", material.SkinTexture},
                        {"level", 0}, {"readback", FpArmTransferJson(atlas)}});
    if (!atlas.Accepted())
    {
      (void)WriteExclusiveFpDepthJson(Path.parent_path() / "fp-arm-atlas-refusal.json", owner.Atlas);
      throw std::runtime_error("FP arm skin-level transfer or state restoration refused");
    }
    Require(WriteExclusiveFpArmBytes(Path.parent_path() / "fp-arm.skin-level0.rgba8", storage,
                                    size_t(atlasWidth) * atlasHeight * 4), "write fresh complete FP arm skin level0");
#else
    throw std::runtime_error("FP arm material capture requires the desktop framebuffer profile");
#endif
  }

  void RecordFpTexturedHeldPixels(const FpHeldBlockAudit &block, const char *stem,
                                  const char *textureSuffix)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    constexpr int width = 1600, height = 900;
    auto &owner = *ModernFpOcclusion;
    const auto &binder = block.Binder;
    Require(block.Requested && block.Issued && !block.Left && !block.Overflow &&
                !block.Unsupported && block.WorldRequested && block.WorldProgramReady &&
                block.CatalogAtlas != 0 && binder.Texture == block.CatalogAtlas,
            "one actual ordinary right-hand textured issue uses its world-light program");
    Require(owner.Pixels.size() == size_t(width) * height && binder.TextureWidth > 0 &&
                binder.TextureHeight > 0 && size_t(binder.TextureWidth) <= size_t(width) &&
                size_t(binder.TextureHeight) <= size_t(height),
            "held block capture fits the existing single full D24 scratch allocation");
    const size_t capacity = owner.Pixels.size() * sizeof(float);
    auto *storage = owner.Pixels.data();
    const auto *actor = World.GetControlledCreature();
    const auto *item = actor ? actor->GetInventory().GetActiveEntryRef() : nullptr;
    const nlohmann::json identity{
        {"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()},
        {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
        {"capture_sequence", RenderFrameSequence + 1}, {"actor_id", actor ? actor->GetId() : 0},
        {"item_instance", item && !item->empty ? item->instanceId : 0}};
    GLint viewport[4]{}, drawFramebuffer = -1, readFramebuffer = -1;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    Require(drawFramebuffer == 0 && readFramebuffer == 0 && viewport[0] == 0 && viewport[1] == 0 &&
                viewport[2] == width && viewport[3] == height,
            "pre-GUI held block capture uses the admitted native framebuffer");
    const auto rgba = ReadFpArmRgba(0, width, height, storage, capacity);
    const auto rgbaFile = std::string(stem) + ".pre-gui.rgba8";
    const auto textureFile = std::string(stem) + textureSuffix;
    const auto textureRefusal = std::string(stem) +
        (std::string(textureSuffix) == ".atlas-level0.rgba8" ? "-atlas-refusal.json" : "-texture-refusal.json");
    owner.Rgba = identity;
    owner.Rgba.update({{"file", rgbaFile}, {"format", "rgba8-bottom-up"},
                       {"width", width}, {"height", height}, {"bytes", size_t(width) * height * 4},
                       {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
                       {"framebuffer", drawFramebuffer}, {"read_framebuffer", readFramebuffer},
                       {"readback", FpArmTransferJson(rgba)}});
    if (!rgba.Accepted())
    {
      (void)WriteExclusiveFpDepthJson(Path.parent_path() / (std::string(stem) + "-rgba-refusal.json"), owner.Rgba);
      throw std::runtime_error("FP held block RGBA transfer or state restoration refused");
    }
    Require(WriteExclusiveFpArmBytes(Path.parent_path() / rgbaFile, storage, capacity),
            "write fresh complete pre-GUI held block RGBA");
    const auto atlas = ReadFpArmAtlas(block.CatalogAtlas, binder.TextureWidth, binder.TextureHeight,
                                      storage, capacity);
    const auto atlasBytes = size_t(binder.TextureWidth) * size_t(binder.TextureHeight) * 4;
    owner.Atlas = identity;
    owner.Atlas.update({{"file", textureFile}, {"format", "rgba8"},
                        {"width", binder.TextureWidth}, {"height", binder.TextureHeight},
                        {"bytes", atlasBytes}, {"texture", block.CatalogAtlas},
                        {"level", 0}, {"readback", FpArmTransferJson(atlas)}});
    if (!atlas.Accepted())
    {
      (void)WriteExclusiveFpDepthJson(Path.parent_path() / textureRefusal, owner.Atlas);
      throw std::runtime_error("FP held block atlas transfer or state restoration refused");
    }
    Require(WriteExclusiveFpArmBytes(Path.parent_path() / textureFile, storage,
                                    atlasBytes), "write fresh complete actual held block atlas level0");
#else
    (void)block;
    (void)stem;
    (void)textureSuffix;
    throw std::runtime_error("FP held block material capture requires desktop OpenGL");
#endif
  }

  void RecordFpHeldBlockAudit(const FpViewmodelDrawParams &params,
                              const FpViewmodelDrawAudit &audit)
  {
    const auto &block = *audit.HeldBlock;
    Require(params.Active && !params.Active->empty &&
                params.Active->kind == InventoryEntryKind::Block && params.Active->Id == "stone" &&
                block.Id == params.Active->Id && block.Issued && !block.Left,
            "held block audit is the actual ordinary stone inventory issue");
    auto row = FpLightInputs(params);
    row.update({{"id", params.Active->Id}, {"hand", "right"},
                {"capture_sequence", RenderFrameSequence + 1},
                {"item_instance", params.Active->instanceId},
                {"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()}});
    auto material = nlohmann::json{
        {"id", block.Id}, {"atlas_name", block.AtlasName},
        {"requested", block.Requested}, {"issued", block.Issued},
        {"overflow", block.Overflow}, {"unsupported", block.Unsupported}, {"left", block.Left},
        {"world_requested", block.WorldRequested}, {"world_program_ready", block.WorldProgramReady},
        {"expected_program", block.ExpectedProgram}, {"unlit_program", block.UnlitProgram},
        {"catalog_atlas", block.CatalogAtlas}, {"requested_intensity", block.RequestedIntensity},
        {"root_mvp", MatrixJson(block.RootMvp)}, {"bound_mvp", MatrixJson(block.BoundMvp)},
        {"mvp_location", block.MvpLocation}, {"socket", {block.Socket.x, block.Socket.y, block.Socket.z}},
        {"source_positions", block.SourcePositions}, {"source_mesh_hash", block.SourceMeshHash},
        {"observer_inline_bytes", sizeof(block)}, {"binder", FpTexturedIssueJson(block.Binder)},
        {"rgba", ModernFpOcclusion->Rgba}, {"atlas_readback", ModernFpOcclusion->Atlas}};
    for (const auto *key : {"world_epoch", "streaming_frame_epoch", "capture_sequence", "actor_id", "item_instance"})
      material[key] = row.at(key);
    row["block_material"] = std::move(material);
    row["occlusion"] = FpToolOcclusionJson(*audit.ToolOcclusion);
    PendingFpHeldBlock = std::move(row);
  }

  void RecordFpProceduralAudit(const FpViewmodelDrawParams &params,
                               const FpViewmodelDrawAudit &audit)
  {
    const auto &procedure = *audit.Procedural;
    const auto &draw = procedure.Draw;
    Require(params.Active && !params.Active->empty &&
                params.Active->kind == InventoryEntryKind::Item &&
                params.Active->Id == "wood_pickaxe" && draw.Id == params.Active->Id &&
                draw.Issued && !draw.Left && !procedure.SourceRead && procedure.FallbackRod &&
                procedure.ParsedPartCount == 0 && procedure.PartCount == 1 && procedure.IssuedParts == 1,
            "actual ordinary tool uses its existing single-part source-coded rod fallback");
    auto row = FpLightInputs(params);
    row.update({{"id", params.Active->Id}, {"hand", "right"},
                {"capture_sequence", RenderFrameSequence + 1},
                {"item_instance", params.Active->instanceId},
                {"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()}});
    auto material = nlohmann::json{
        {"id", draw.Id}, {"model_path", procedure.ModelPath}, {"texture_role", procedure.TextureRole},
        {"source_read", procedure.SourceRead}, {"fallback_rod", procedure.FallbackRod},
        {"parsed_part_count", procedure.ParsedPartCount}, {"part_count", procedure.PartCount},
        {"issued_parts", procedure.IssuedParts},
        {"part_offset", {procedure.PartOffset.x, procedure.PartOffset.y, procedure.PartOffset.z}},
        {"part_extent", {procedure.PartSize.x, procedure.PartSize.y, procedure.PartSize.z}},
        {"part_rgb", procedure.SelectorRgb},
        {"requested", draw.Requested}, {"issued", draw.Issued},
        {"overflow", draw.Overflow}, {"unsupported", draw.Unsupported}, {"left", draw.Left},
        {"world_requested", draw.WorldRequested}, {"world_program_ready", draw.WorldProgramReady},
        {"expected_program", draw.ExpectedProgram}, {"unlit_program", draw.UnlitProgram},
        {"metal_texture", draw.CatalogAtlas}, {"requested_intensity", draw.RequestedIntensity},
        {"root_mvp", MatrixJson(draw.RootMvp)}, {"bound_mvp", MatrixJson(draw.BoundMvp)},
        {"mvp_location", draw.MvpLocation}, {"socket", {draw.Socket.x, draw.Socket.y, draw.Socket.z}},
        {"source_positions", draw.SourcePositions}, {"source_mesh_hash", draw.SourceMeshHash},
        {"observer_inline_bytes", sizeof(procedure)}, {"binder", FpTexturedIssueJson(draw.Binder)},
        {"rgba", ModernFpOcclusion->Rgba}, {"texture_readback", ModernFpOcclusion->Atlas}};
    for (const auto *key : {"world_epoch", "streaming_frame_epoch", "capture_sequence", "actor_id", "item_instance"})
      material[key] = row.at(key);
    row["procedural_material"] = std::move(material);
    row["occlusion"] = FpToolOcclusionJson(*audit.ToolOcclusion);
    PendingFpProcedural = std::move(row);
  }

  nlohmann::json FpToolOcclusionJson(const FpToolOcclusionAudit &witness) const
  {
    auto arms = nlohmann::json::array();
    for (const auto &arm : witness.Arms)
      arms.push_back({{"hand", arm.Left ? "left" : "right"}, {"bone", arm.Bone},
                      {"cube", arm.Cube}, {"indices", arm.Indices}, {"mesh_hash", arm.MeshHash},
                      {"program", arm.Program}, {"texture", arm.Texture},
                      {"mvp_location", arm.MvpLocation}, {"bound_mvp", MatrixJson(arm.BoundMvp)}});
    NameStorageEnvelope storage;
    const auto armRequest = NameStorageBufferRequest(
        witness.Arms.capacity(), sizeof(FpToolArmIssue), storage);
    nlohmann::json result{{"species", witness.Species}, {"backend", witness.Backend},
            {"appearance", witness.Appearance}, {"arm_directory", witness.ArmDirectory},
            {"arm_file", witness.ArmFile}, {"geometry", witness.Geometry},
            {"has_arm_source", witness.HasArmSource},
            {"motion", {{"wield_offset", {witness.WieldOffset.x, witness.WieldOffset.y}},
                        {"bob", {witness.Bob.x, witness.Bob.y}}, {"bob_phase", witness.BobPhase},
                        {"animation", witness.Animation}, {"has_animation", witness.HasAnimation},
                        {"dig", witness.Dig}, {"use_phase", witness.UsePhase},
                        {"use_held", witness.UseHeld}, {"carry_hands", witness.CarryHands},
                        {"throw_charge", witness.ThrowCharge}, {"bow_charge", witness.BowCharge},
                        {"bow_weight", witness.BowWeight}, {"authored_bow", witness.AuthoredBow},
                        {"offhand_active", witness.OffhandActive}}},
            {"arms", std::move(arms)}, {"stages", ModernFpOcclusion->Stages},
            {"audit_inline_bytes", sizeof(witness)},
            {"native_owner_inline_bytes", sizeof(NativeFpToolOcclusion)},
            {"arm_issue_inline_bytes", sizeof(FpToolArmIssue)},
            {"arm_issue_capacity", witness.Arms.capacity()},
            {"arm_issue_requested_bytes", armRequest}};
    if (ModernFpOcclusion->Material)
      result["arm_material"] = FpArmMaterialJson();
    return result;
  }

  void RecordModernFpToolAudit(const FpViewmodelDrawParams &params,
                               const FpViewmodelDrawAudit &audit)
  {
    if (!audit.MainHandField || !params.Active || params.Active->empty ||
        params.Active->Id != Ids[Index] ||
        params.Active->instanceId != audit.MainHandInstance)
      return;
    const auto &field = *audit.MainHandField;
    auto row = FpLightInputs(params);
    row["id"] = params.Active->Id;
    row["item_instance"] = audit.MainHandInstance;
    row["hand"] = "right";
    row["world_epoch"] = World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    row["model_path"] = field.ModelPath.generic_string();
    row["matching_requests"] = field.MatchingRequests;
    row["framebuffer_srgb"] = field.FramebufferSrgb;
    row["camera_view"] = MatrixJson(World.GetCurrentUserCamera()->GetViewMatrix());
    auto primitives = nlohmann::json::array();
    for (const auto &draw : field.Draws)
      primitives.push_back(
          {{"primitive", draw.Primitive}, {"node", draw.Node},
           {"material", draw.Material}, {"indices", draw.Indices},
           {"program", draw.Program}, {"texture", draw.Texture},
           {"albedo_unit", draw.AlbedoUnit}, {"active_texture_unit", draw.ActiveTextureUnit},
           {"uniforms_present", draw.UniformsPresent},
           {"model", MatrixJson(draw.Model)}, {"mvp", MatrixJson(draw.Mvp)},
           {"camera", {draw.Camera.x, draw.Camera.y, draw.Camera.z}},
           {"light_direction", {draw.LightDirection.x, draw.LightDirection.y, draw.LightDirection.z}},
           {"color", {draw.Color.r, draw.Color.g, draw.Color.b, draw.Color.a}},
           {"fog_color", {draw.FogColor.r, draw.FogColor.g, draw.FogColor.b}},
           {"emissive", {draw.Emissive.r, draw.Emissive.g, draw.Emissive.b}},
           {"uniform_gain", draw.UniformGain}, {"inspection_mode", draw.InspectionMode},
           {"ambient", draw.Ambient}, {"fog", draw.Fog},
           {"metallic", draw.Metallic}, {"roughness", draw.Roughness}});
    row["primitives"] = std::move(primitives);
    if (audit.ToolOcclusion)
      row["occlusion"] = FpToolOcclusionJson(*audit.ToolOcclusion);
    PendingModernFpTool = std::move(row);
  }

  void ValidateModernFpToolCapture(const nlohmann::json &frame)
  {
    const auto &audit = frame.at("modern_fp_tool");
    Require(audit.is_object() &&
                audit.at("audit_sequence") == frame.at("capture_sequence") &&
                audit.at("world_epoch") == frame.at("world_epoch") &&
                audit.at("streaming_frame_epoch") == frame.at("streaming_frame_epoch") &&
                audit.at("item_instance").get<uint64_t>() > 0 &&
                audit.at("item_instance") == frame.at("active_item_instance"),
            "modern first-person tool audit belongs to the captured equipped instance and frame");
    const auto &light = audit.at("light_sample");
    Require(light.at("physical").get<bool>() && light.at("ready").get<bool>() &&
                light.at("state") == static_cast<int>(SceneLightState::Computed) &&
                light.at("field_incarnation").get<uint64_t>() > 0 &&
                light.at("field_revision").get<uint64_t>() > 0,
            "modern first-person tool uses certified light at the actor eye");
    const auto &primitives = audit.at("primitives");
    Require(audit.at("matching_requests") == 1 && primitives.size() == 5,
            "one modern mining tool issued all five source primitives");
    for (const auto &draw : primitives)
      Require(draw.at("uniforms_present").get<bool>() &&
                  draw.at("program").get<GLuint>() != 0 &&
                  draw.at("texture").get<GLuint>() != 0 &&
                  draw.at("indices").get<size_t>() != 0,
              "modern tool primitive issued with the actual shader and texture");
    if (ModernFpOcclusion)
    {
      const auto &occlusion = audit.at("occlusion");
      Require(occlusion.at("has_arm_source").get<bool>() &&
                  occlusion.at("backend") == "bone_skeleton" &&
                  occlusion.at("arms").size() == 6 &&
                  occlusion.at("stages").size() == 2,
              "modern tool captured both authored arms and both depth stages");
    }
  }

  void ValidateLegacyFpCapture(const nlohmann::json &frame,
                               const InventoryEntryRef *active)
  {
    const auto &audit = frame.at("legacy_fp");
    Require(audit.is_object() &&
                audit.at("audit_sequence") == frame.at("capture_sequence"),
            "legacy first-person audit belongs to the captured frame");
    Require(active && !active->empty && active->kind == InventoryEntryKind::Item &&
                active->Id == Ids[Index] &&
                audit.at("world_lighting").get<bool>(),
            "actual equipped item enables legacy world lighting");
    const auto &light = audit.at("light_sample");
    Require(light.at("physical").get<bool>() && light.at("ready").get<bool>() &&
                light.at("state") == static_cast<int>(SceneLightState::Computed) &&
                light.at("field_incarnation").get<uint64_t>() > 0 &&
                light.at("field_revision").get<uint64_t>() > 0,
            "first-person eye cell supplies certified physical light");

    const bool left = Request.value("hand", "right") == "left";
    const float expectedIntensity = audit.at("item_light_intensity").get<float>();
    size_t matchingPrimitives = 0;
    for (const auto &item : audit.at("primitives"))
    {
      if (item.at("id") != Ids[Index] || item.at("left") != left)
        continue;
      ++matchingPrimitives;
      Require(item.at("mesh_hash").get<uint64_t>() != 0 &&
                  item.at("index_count").get<size_t>() != 0 &&
                  item.at("program").get<GLuint>() != 0 &&
                  item.at("texture").get<GLuint>() != 0 &&
                  item.at("world_lighting").get<bool>() &&
                  item.at("uniform_location").get<GLint>() >= 0 &&
                  item.at("uniform_light_intensity").is_number() &&
                  std::abs(item.at("uniform_light_intensity").get<float>() -
                           expectedIntensity) <= 1e-6f,
              "legacy primitive was drawn with the actual field uniform");
    }
    Require(matchingPrimitives == 3,
            "all three legacy fixture primitives were drawn in the requested hand");
  }
  void ValidateLegacyLooseCapture(const nlohmann::json &frame)
  {
    const auto &audit = frame.at("legacy_loose");
    Require(audit.is_object() &&
                audit.at("audit_sequence") == frame.at("capture_sequence") &&
                audit.at("world_epoch") == frame.at("world_epoch") &&
                audit.at("streaming_frame_epoch") == frame.at("streaming_frame_epoch"),
            "legacy loose draws belong to the captured world and frame");
    Require(frame.at("matching_body").get<bool>() &&
                audit.at("body_id") == BodyId && audit.at("item_id") == Ids[Index] &&
                audit.at("item_instance") == frame.at("item_instance") &&
                audit.at("uncarried").get<bool>() && audit.at("on_support").get<bool>() &&
                audit.at("item_instance").get<uint64_t>() > 0 &&
                audit.at("admissions") == 1 && audit.at("sample_requests") == 1,
            "one admitted legacy loose body requested its own light");
    const auto &sample = audit.at("light_sample");
    Require(sample.at("physical").get<bool>() && sample.at("ready").get<bool>() &&
                sample.at("state") == static_cast<int>(SceneLightState::Computed) &&
                sample.at("field_incarnation").get<uint64_t>() > 0 &&
                sample.at("field_revision").get<uint64_t>() > 0,
            "legacy loose item samples current certified physical light");
    const auto expected = glm::vec2(sample.at("sky").get<float>(),
                                    sample.at("block_light").get<float>()) /
                          float(kMaxLightLevel);
    const auto &primitives = audit.at("primitives");
    Require(primitives.size() == 3,
            "all three legacy loose fixture primitives entered the draw queue");
    for (const auto &draw : primitives)
    {
      const auto &light = draw.at("uniform_sky_block");
      Require(draw.at("issues") == 1 && draw.at("uniforms_present").get<bool>() &&
                  draw.at("bound_mvp_matches").get<bool>() &&
                  draw.at("bound_texture_matches").get<bool>() &&
                  draw.at("program").get<unsigned>() > 0 &&
                  draw.at("texture").get<unsigned>() > 0 &&
                  draw.at("mesh_hash").get<uint64_t>() > 0 &&
                  draw.at("index_count").get<size_t>() > 0 &&
                  draw.at("uniform_lit_enabled").get<float>() > .5f &&
                  std::abs(light[0].get<float>() - expected.x) <= 1e-6f &&
                  std::abs(light[1].get<float>() - expected.y) <= 1e-6f,
              "issued legacy loose primitive binds the admitted body light");
    }
  }

  void ValidateLegacyHeldCarrierCapture(const nlohmann::json &frame)
  {
    const auto &audit = frame.at("legacy_held_carrier");
    Require(audit.is_object() && audit.at("audit_sequence") == frame.at("capture_sequence") &&
                audit.at("world_epoch") == frame.at("world_epoch") &&
                audit.at("streaming_frame_epoch") == frame.at("streaming_frame_epoch") &&
                audit.at("creature_generation") == frame.at("creature_generation") &&
                audit.at("actor_id") == frame.at("actor_id") &&
                audit.at("item_instance") == frame.at("active_item_instance"),
            "one selected inventory-held item belongs to the captured carrier and frame");
    Require(!frame.at("matching_body").get<bool>() && frame.at("physical_bodies") == 0 &&
                frame.at("carry_hands") == 0 && frame.at("active_item") == "raw_meat" &&
                audit.at("sample_requests") == 1 && audit.at("held_submissions") == 1 && audit.at("stamps") == 3,
            "ordinary carrier samples once and stamps one actual three-primitive held range");
    const auto &sample = audit.at("sample");
    Require(sample.at("physical").get<bool>() && sample.at("ready").get<bool>() &&
                sample.at("state") == static_cast<int>(SceneLightState::Computed) &&
                sample.at("field_incarnation").get<uint64_t>() > 0 &&
                sample.at("field_revision").get<uint64_t>() > 0,
            "the carrier uses a current certified physical sample");
    const auto &captureField = frame.at("carrier_field");
    for (const char *key : {"cell", "physical", "ready", "state", "packed", "field_incarnation", "field_revision"})
      Require(captureField.at(key) == sample.at(key), "the admitted sample remains current at capture");
    for (const auto &draw : audit.at("primitives"))
    {
      Require(draw.at("issues") == 1 && draw.at("uniforms_present").get<bool>() &&
                  draw.at("program").get<unsigned>() > 0 && draw.at("texture").get<unsigned>() > 0 &&
                  draw.at("texture") == draw.at("submitted_texture") &&
                  draw.at("bound_mvp") == draw.at("submitted_mvp") &&
                  draw.at("stamped_sky_block") == draw.at("uniform_sky_block") &&
                  draw.at("uniform_sky_block") == audit.at("presentation").at("eased"),
              "each actual held primitive binds the naturally eased carrier light");
    }
    if (RequireLegacyHeldCarrierOcclusion)
    {
      const auto &occlusion = audit.at("occlusion");
      Require(occlusion.at("capture_sequence") == frame.at("capture_sequence") &&
                  occlusion.at("actor_id") == frame.at("actor_id") &&
                  occlusion.at("item_instance") == frame.at("active_item_instance") &&
                  occlusion.at("world_epoch") == frame.at("world_epoch") &&
                  occlusion.at("streaming_frame_epoch") == frame.at("streaming_frame_epoch") &&
                  occlusion.at("depth").at("readback").at("accepted") == true,
              "complete actor prefix and accepted pre-GUI depth belong to the held capture");
    }
  }

  void ValidateLegacyPhysicalCargoCapture(const nlohmann::json &frame)
  {
    const auto &audit = frame.at("legacy_physical_cargo");
    const auto &grab = Report.at("physical_grab");
    for (const char *key : {"capture_sequence", "world_epoch", "streaming_frame_epoch", "creature_generation",
                            "actor_id", "body_id", "item_instance"})
      Require(audit.at(key) == frame.at(key), "same-frame ordinary physical cargo identity");
    Require(grab.at("body_id") == frame.at("body_id") && grab.at("item_instance") == frame.at("item_instance") &&
                grab.at("before_carrier_id") == 0 && grab.at("after_carrier_id") == frame.at("carrier_id") &&
                frame.at("carrier_id") == frame.at("actor_id") && audit.at("admissions") == 1 &&
                audit.at("sample_requests") == 1,
            "routed V grabbed the admitted single physical cargo with one actual sample request");
    const auto &sample = audit.at("sample");
    const auto &captured = frame.at("cargo_field");
    Require(sample.at("physical").get<bool>() && sample.at("ready").get<bool>() &&
                sample.at("state") == static_cast<int>(SceneLightState::Computed) &&
                sample.at("field_incarnation").get<uint64_t>() > 0 && sample.at("field_revision").get<uint64_t>() > 0 &&
                audit.at("body_position") == captured.at("body_position") &&
                audit.at("rounded_cell_solid") == captured.at("rounded_cell_solid"),
            "physical cargo requests its own current certified presentation cell");
    for (const char *key : {"cell", "physical", "ready", "state", "packed", "field_incarnation", "field_revision"})
      Require(sample.at(key) == captured.at(key), "the cargo sample remains current at capture");
    for (const auto &draw : audit.at("primitives"))
      Require(draw.at("issues") == 1 && draw.at("uniforms_present").get<bool>() &&
                  draw.at("program").get<unsigned>() > 0 && draw.at("texture").get<unsigned>() > 0 &&
                  draw.at("texture") == draw.at("submitted_texture") && draw.at("bound_mvp") == draw.at("submitted_mvp") &&
                  draw.at("stamped_sky_block") == draw.at("uniform_sky_block"),
              "actual legacy cargo primitive binds its admitted world light and transform");
  }

  static double Seconds(Clock::time_point time)
  {
    return std::chrono::duration<double>(Clock::now() - time).count();
  }
  std::string StageName() const
  {
    if (Interaction == "utility")
    {
      const char *names[] = {"equipped", "success",  "settled", "refused",
                             "empty",    "restored", "idle",    "finished"};
      return names[Stage];
    }
    if (Interaction == "use")
    {
      const char *names[] = {"equipped",  "partial",       "canceled",
                             "restored",  "ready",         "completed",
                             "restarted", "canceled-again"};
      return names[Stage];
    }
    const char *names[] = {"equipped", "windup",  "canceled", "placed",
                           "grabbed",  "rewound", "released", "landed"};
    return names[Stage];
  }
  double StageDelay() const
  {
    if (Interaction.empty())
      return .45;
    if (Interaction == "utility")
      return Stage == 1 || Stage == 3 ? .08 : Stage == 2 ? .45 : .15;
    if (Interaction == "use")
      return Stage == 4                 ? UseDuration + .15
             : Stage == 1 || Stage == 6 ? .18
                                        : .2;
    const double delays[] = {.45, .25, .15, .2, .25, .45, .06, 1.3};
    return delays[Stage];
  }
  void Require(bool condition, const std::string &name)
  {
    Report["checks"].push_back(
        {{"name", Ids[Index] + " " + StageName() + " " + name},
         {"passed", condition}});
    if (!condition)
    {
      Report["passed"] = false;
      std::ofstream(Path) << Report.dump(2) << '\n';
      throw std::runtime_error("World item interaction failed: " + Ids[Index] +
                               " " + StageName() + " " + name);
    }
  }
  void ValidateInteraction(UWorld &world)
  {
    auto *actor = world.GetControlledCreature();
    const auto &inv = actor->GetInventory();
    const auto bodies = UWorldItemSystem::Instance().GetItems();
    int units = 0;
    auto inspect = [&](const InventoryEntryRef &e)
    {
      if (e.empty || e.Id != Original.Id)
        return;
      units += e.count;
      Require(e.instanceId == Original.instanceId && e.wear == Original.wear &&
                  e.broken == Original.broken &&
                  e.contentsId == Original.contentsId &&
                  e.contentsUnits == Original.contentsUnits &&
                  !e.IsCatalogReference(),
              "instance, wear and contents preserved");
    };
    for (size_t slot = 0; slot < UCreatureInventory::kSlotCount; ++slot)
      inspect(inv.GetSlot(slot));
    for (const auto &body : bodies)
      inspect(body.stack);
    Require(units == 1, "exactly one finite unit across inventory and world");
    const bool held = Stage == 1 || Stage == 2 || Stage == 4 || Stage == 5;
    Require(UWorldItemSystem::Instance().HasCargo(actor->GetId()) == held,
            "expected ownership of hands");
    if (held)
      Require(actor->CarryHandCount > 0, "hand occupancy supplied by gameplay");
    if (held && Request.value("perspective", "first") == "first")
    {
      Require(FpWorldArms, "carrying uses the actual world skeleton arms");
    }
    if (held && Request.value("perspective", "first") == "first" &&
        !FpWorldArms)
    {
      Require(FpContacts && FpRightGap < .001f,
              "rendered right palm meets cargo contact");
      if (actor->CarryHandCount == 2)
        Require(FpLeftGap < .001f, "rendered left palm meets cargo contact");
    }
    if (held &&
        (Request.value("perspective", "first") != "first" || FpWorldArms))
    {
      const auto contacts = TpContacts(world);
      Require(contacts.size() == size_t(actor->CarryHandCount),
              "both TP palms are observed");
      for (const auto &contact : contacts)
        Require(
            contact.at("gap").get<float>() < .035f,
            "TP palm meets actual carried model contact without stretching");
    }
    if (Stage == 6 || Stage == 7)
    {
      auto body = std::find_if(bodies.begin(), bodies.end(),
                               [&](const auto &b) { return b.id == BodyId; });
      Require(body != bodies.end(), "released finite body still exists");
      if (Stage == 7)
        Require(!body->flying, "released body reaches support");
    }
    if (Stage == 2)
      Require(actor->ThrowCharge == 0,
              "Escape canceled charge while preserving cargo");
    if (Stage == 1 || Stage == 5)
      Require(actor->ThrowCharge > .05f,
              "charge advanced through the game tick");
  }
  void ValidateUse(UWorld &world)
  {
    auto *actor = world.GetControlledCreature();
    const auto &inv = actor->GetInventory();
    const auto *definition = world.GetItemDefinitionStorage()->Get(Original.Id);
    const bool ranged = definition->Ranged.Enabled;
    const bool finiteCost = !inv.IsCreative() && Stage >= 5;
    const bool container = Original.contentsUnits > 0;
    const int expectedCount =
        Original.count - (finiteCost && !ranged && !container ? 1 : 0);
    Require(inv.Count(InventoryEntryKind::Item, Original.Id) == expectedCount,
            "use changes finite count only on successful completion");
    const auto &entry = inv.GetSlot(0);
    Require(entry.instanceId == Original.instanceId && entry.Id == Original.Id,
            "use preserves the selected stack/instance identity");
    if (container)
      Require(entry.contentsUnits ==
                  Original.contentsUnits - (finiteCost ? 1 : 0),
              "drink changes contents exactly once and respects mode policy");
    if (ranged)
    {
      Require(inv.Count(InventoryEntryKind::Item, "arrow") ==
                  3 - (finiteCost ? 1 : 0),
              "bow spends ammunition exactly once and respects mode policy");
      size_t arrows = 0;
      for (const auto &body : UWorldItemSystem::Instance().GetItems())
        if (!body.creatureId && body.stack.Id == definition->Ranged.AmmoId)
          arrows += size_t(body.stack.count);
      Require(arrows == (Stage >= 5 ? 1u : 0u),
              "only the completed bow input creates a persistent arrow");
    }
    const float phase = ranged ? actor->BowCharge : actor->ActiveItemUsePhase();
    if (Stage == 1 || Stage == 6)
      Require(phase > .01f && phase < 1.f,
              "held input advances a partial visual phase");
    else if (Stage == 4)
      Require(phase >= .999f, "fully held input reaches its ready phase");
    else
      Require(phase == 0.f,
              "idle, completion and cancellation clear the use phase");
    if (Stage == 2 || Stage == 7)
      Require(!inv.GetActiveEntryRef() || inv.GetActiveEntryRef()->empty,
              "routed hotbar key selects the empty cancellation slot");
    else if (Request.value("perspective", "first") == "first")
    {
      bool rendered = false;
      for (const auto &item : FpItems)
        if (item.at("id") == Original.Id)
        {
          rendered = item.at("visible_primitives").get<size_t>() > 0;
          Require(
              std::abs(
                  item.at(ranged ? "bow_charge" : "use_phase").get<float>() -
                  phase) < .001f,
              "actual FP draw consumes the authoritative use phase");
          if (container)
            Require(item.at("contents_units") == entry.contentsUnits &&
                        item.at("has_water") == true,
                    "actual FP draw consumes current container contents");
        }
      Require(rendered, "active item is drawn during real use input");
    }
  }
  bool AdvanceUse()
  {
#if defined(__ANDROID__)
    throw std::runtime_error(
        "Use capture requires desktop GLFW input callbacks");
#else
    auto *window = glfwGetCurrentContext();
    if (!window)
      throw std::runtime_error("Use capture has no current window");
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    glfwSetCursorPos(window, width * .5, height * .5);
    auto mouse = [&](bool pressed)
    {
      UInputManager::GLFWMouseButtonCallback(
          window, GLFW_MOUSE_BUTTON_RIGHT, pressed ? GLFW_PRESS : GLFW_RELEASE,
          0);
    };
    auto key = [&](int code)
    {
      UInputManager::GLFWKeyCallback(window, code, 0, GLFW_PRESS, 0);
      UInputManager::GLFWKeyCallback(window, code, 0, GLFW_RELEASE, 0);
    };
    if (Stage == 0 || Stage == 3 || Stage == 5)
      mouse(true);
    else if (Stage == 1 || Stage == 6)
    {
      key(GLFW_KEY_2);
      mouse(false);
    }
    else if (Stage == 2)
      key(GLFW_KEY_1);
    else if (Stage == 4)
    {
      mouse(false);
      if (Original.Id == "wood_bow")
      {
        bool launched = false;
        for (const auto &body : UWorldItemSystem::Instance().GetItems())
          launched |= body.arrow && body.flying && body.throwerId != 0;
        Require(
            launched,
            "mouse release creates a flying arrow before collision resolution");
      }
    }
    if (Stage == 7)
      return false;
    ++Stage;
    ItemStarted = Clock::now();
    return true;
#endif
  }
  nlohmann::json TpContacts(UWorld &world)
  {
    auto *actor = world.GetControlledCreature();
    auto *visual = actor->GetVisual();
    nlohmann::json result = nlohmann::json::array();
    glm::vec3 right, left;
    if (visual && ResolveCarryContacts(world, *actor, right, left))
      for (int hand = 0; hand < actor->CarryHandCount; ++hand)
      {
        const char *name = hand ? "leftItem" : "rightItem";
        glm::mat4 frame;
        glm::vec3 low, high;
        if (!visual->GetWorldBoneTransform(name, frame) ||
            !visual->GetBoneLocalBounds(name, low, high))
          continue;
        const auto palm = glm::vec3(
            frame * glm::vec4(CreaturePalmGripPosition(low, high), 1));
        const auto target = hand ? left : right;
        glm::mat4 shoulder(1), elbow(1);
        visual->GetWorldBoneTransform(hand ? "leftArm" : "rightArm", shoulder);
        visual->GetWorldBoneTransform(hand ? "leftForearm" : "rightForearm",
                                      elbow);
        const float upper =
            glm::distance(glm::vec3(shoulder[3]), glm::vec3(elbow[3]));
        const float lower = glm::distance(glm::vec3(elbow[3]), palm);
        result.push_back(
            {{"shoulder", {shoulder[3].x, shoulder[3].y, shoulder[3].z}},
             {"target_distance", glm::distance(glm::vec3(shoulder[3]), target)},
             {"reach_min", std::abs(upper - lower)},
             {"reach_max", upper + lower},
             {"hand", name},
             {"gap", glm::distance(palm, target)},
             {"palm", {palm.x, palm.y, palm.z}},
             {"target", {target.x, target.y, target.z}}});
      }
    return result;
  }
  bool AdvanceInteraction(UWorld &world, UApplication &app)
  {
    if (Interaction == "utility")
      return AdvanceUtility(app);
    if (Interaction == "use")
      return AdvanceUse();
    auto *actor = world.GetControlledCreature();
    auto camera = world.GetCurrentUserCamera();
    auto key = [&](int code, int action = GLFW_PRESS)
    { app.RouteKey(code, action, 0); };
    if (Stage == 0 || Stage == 4)
    {
      if (Stage == 4)
      {
        Yaw = 90;
        Pitch = -5;
      }
      if (Stage == 0 && Subject == "creature")
        key(GLFW_KEY_V);
      key(GLFW_KEY_R);
    }
    else if (Stage == 1)
    {
      key(GLFW_KEY_ESCAPE);
      key(GLFW_KEY_R, GLFW_RELEASE);
    }
    else if (Stage == 2)
      key(GLFW_KEY_V);
    else if (Stage == 3)
    {
      const auto bodies = UWorldItemSystem::Instance().GetItems();
      auto body = std::find_if(bodies.begin(), bodies.end(),
                               [&](const auto &b) { return b.id == BodyId; });
      glm::vec3 center;
      if (Subject == "creature")
      {
        const auto *target = world.GetCreature(CargoCreature);
        Require(target != nullptr, "placed creature remains in its registry");
        center = target->GetCollisionVolume().center;
      }
      else
      {
        Require(body != bodies.end(), "placed body remains available for grab");
        center = body->position;
      }
      const auto d = center - camera->GetPosition();
      Yaw = glm::degrees(std::atan2(d.z, d.x));
      Pitch = glm::degrees(std::atan2(d.y, glm::length(glm::vec2(d.x, d.z))));
      camera->SetOrientation(Yaw, Pitch);
      actor->SetOrientation(ModelYawFromCameraYaw(Yaw), Pitch);
      if (RequireLegacyPhysicalCargo)
      {
        // This is the existing gameplay V path on the body placed by Stage 2.
        // The before and after receipts independently identify that object.
        Report["physical_grab"] = {{"body_id", body->id}, {"item_instance", body->stack.instanceId},
                                   {"before_carrier_id", body->carrierId}, {"after_carrier_id", 0},
                                   {"routed_key", "V"}, {"body_position", {center.x, center.y, center.z}}};
        Require(body->carrierId == 0 && body->stack.instanceId == Original.instanceId,
                "routed grab starts from the same loose finite item instance");
      }
      key(GLFW_KEY_V);
      if (RequireLegacyPhysicalCargo)
      {
        const auto after = UWorldItemSystem::Instance().GetItems();
        const auto grabbed = std::find_if(after.begin(), after.end(),
                                          [&](const auto &entry) { return entry.id == BodyId; });
        if (grabbed != after.end())
          Report["physical_grab"]["after_carrier_id"] = grabbed->carrierId;
        Require(grabbed != after.end() && grabbed->carrierId == actor->GetId() &&
                    grabbed->stack.instanceId == Original.instanceId,
                "normal V grab gives the selected physical body to the controlled actor");
      }
    }
    else if (Stage == 5)
    {
      key(GLFW_KEY_R, GLFW_RELEASE);
      const auto bodies = UWorldItemSystem::Instance().GetItems();
      const auto body =
          std::find_if(bodies.begin(), bodies.end(),
                       [&](const auto &b) { return b.id == BodyId; });
      Require(body != bodies.end() && !body->carrierId && body->flying &&
                  glm::length(body->velocity) > 1.f,
              "R release supplies a real flight impulse before collision "
              "resolution");
    }
    if (Stage == 7)
      return false;
    if (Stage == 0 || Stage == 3)
      for (const auto &body : UWorldItemSystem::Instance().GetItems())
        if (body.carrierId == actor->GetId())
          BodyId = body.id;
    ++Stage;
    ItemStarted = Clock::now();
    return true;
  }
  void PrepareUtility(UWorld &world)
  {
    if (Original.Id != "shears" && Original.Id != "flint_and_steel")
      throw std::runtime_error(
          "Utility capture supports shears and flint/steel");
    UtilityPending = false;
    UtilityWear = Original.wear;
    UtilityPosition = Base + glm::ivec3(Original.Id == "shears" ? -2 : 2, 1, 2);
    auto definitions = world.GetBlockRegistry().GetDefinitionsShared();
    if (!definitions)
      throw std::runtime_error("Utility QA has no material definitions");
    if (!UtilityCatalog)
      UtilityCatalog = definitions->GetCatalogSnapshot();
    else
      definitions->ReplaceAll(UtilityCatalog->ById, UtilityCatalog->NameToId);
    const auto &registry = world.GetBlockRegistry();
    const bool shears = Original.Id == "shears";
    const std::vector<std::string> candidates =
        shears ? std::vector<std::string>{"tree_leaves", "mtg_leaves",
                                          "leaves_transparent"}
               : std::vector<std::string>{"wood", "mtg_wood", "woodPlank"};
    BlockId chosen = BLOCK_AIR;
    for (const auto &name : candidates)
    {
      const auto id = registry.GetIdByTypeName(name);
      if (id != BLOCK_AIR)
      {
        chosen = id;
        break;
      }
    }
    if (chosen == BLOCK_AIR)
      throw std::runtime_error("Cannot find utility target block");
    if (!shears)
    {
      // An explicit QA material opts into the existing fire contract. Shipped
      // pack data stays unchanged; visual QA must not rebalance every wood.
      auto byId = UtilityCatalog->ById;
      auto found = byId.find(chosen);
      if (found == byId.end())
        throw std::runtime_error("Utility QA target has no material profile");
      UtilityMaterial = chosen;
      found->second.Physics.Flammable =
          ParsePhysicsFromJson(nlohmann::json{{"flammable", true}}).Flammable;
      definitions->ReplaceAll(std::move(byId), UtilityCatalog->NameToId);
      Report["qa_explicit_flammable_material"] =
          registry.GetTypeNameById(chosen);
      if (!registry.IsFlammable(chosen))
        throw std::runtime_error("Explicit QA flammability did not load");
    }
    world.GetBlockWorld().SetBlock(UtilityPosition, chosen);
    world.RelightPlayerEdit({UtilityPosition}, Base.y);
    world.InvalidateBlockMesh();
    const auto eye = glm::vec3(Base) + glm::vec3(0, .501f, 0) +
                     world.GetControlledCreature()->GetEyeOffset();
    const auto d = glm::vec3(UtilityPosition) - eye;
    Yaw = glm::degrees(std::atan2(d.z, d.x));
    Pitch = glm::degrees(std::atan2(d.y, glm::length(glm::vec2(d.x, d.z))));
  }
  void DispatchUtility(UWorld &world)
  {
#if defined(__ANDROID__)
    throw std::runtime_error("Utility capture requires desktop GLFW callbacks");
#else
    auto *window = glfwGetCurrentContext();
    if (!window)
      throw std::runtime_error("Utility capture has no current window");
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    glfwSetCursorPos(window, width * .5, height * .5);
    world.GetCurrentUserCamera()->SetOrientation(Yaw, Pitch);
    for (int action : {GLFW_PRESS, GLFW_RELEASE})
      UInputManager::GLFWMouseButtonCallback(window, GLFW_MOUSE_BUTTON_RIGHT,
                                             action, 0);
#endif
  }
  bool AdvanceUtility(UApplication &app)
  {
    if (Stage == 0 || Stage == 2)
    {
      // Leave one ordinary frame after PNG readback before dispatching input;
      // its preceding wall time must not consume a newly created short pulse.
      UtilityPending = true;
      UtilityDispatchWait = 1;
    }
    else if (Stage == 3 || Stage == 4)
    {
      const int key = Stage == 3 ? GLFW_KEY_2 : GLFW_KEY_1;
      app.RouteKey(key, GLFW_PRESS, 0);
      app.RouteKey(key, GLFW_RELEASE, 0);
    }
    if (Stage == 7)
      return false;
    ++Stage;
    ItemStarted = Clock::now();
    return true;
  }
  void ValidateUtility(UWorld &world)
  {
    auto *actor = world.GetControlledCreature();
    const auto &entry = actor->GetInventory().GetSlot(0);
    Require(entry.Id == Original.Id &&
                entry.instanceId == Original.instanceId && entry.count == 1,
            "utility use preserves its finite instance");
    const float phase = actor->ActiveItemUsePhase();
    if (Stage == 1)
    {
      Require(phase > 0 && phase < 1,
              "successful utility action produces a real pulse");
      UtilityWear = entry.wear;
      if (Original.Id == "shears")
      {
        int fiber = actor->GetInventory().Count(InventoryEntryKind::Item,
                                                "plant_fiber");
        for (const auto &body : UWorldItemSystem::Instance().GetItems())
          if (!body.creatureId && body.stack.Id == "plant_fiber")
            fiber += body.stack.count;
        Require(world.GetBlockWorld().GetBlock(UtilityPosition) == BLOCK_AIR &&
                    fiber >= 2,
                "shearing removes real foliage and preserves the harvest");
      }
    }
    else
      Require(phase == 0,
              "idle/refused utility action has no stale animation pulse");
    if (Stage > 1)
      Require(entry.wear == UtilityWear,
              "refusal and slot changes do not add wear");
    if (actor->GetInventory().IsCreative())
      Require(entry.wear == Original.wear,
              "creative utility actions preserve wear");
    if (Stage == 4)
      Require(!actor->GetInventory().GetActiveEntryRef() ||
                  actor->GetInventory().GetActiveEntryRef()->empty,
              "utility slot cancellation selects the empty slot");
    else if (Request.value("perspective", "first") == "first")
    {
      bool drawn = false;
      for (const auto &item : FpItems)
        if (item.at("id") == Original.Id)
        {
          drawn = item.at("visible_primitives").get<size_t>() > 0;
          Require(std::abs(item.at("use_phase").get<float>() - phase) < .001f,
                  "actual utility draw receives the gameplay pulse");
        }
      Require(drawn, "the utility remains rendered throughout its action");
    }
  }
  void PrepareCreature(UWorld &world)
  {
    if (CargoCreature)
      world.RemoveCreature(CargoCreature);
    auto &physics = UWorldItemSystem::Instance();
    physics.Clear();
    auto *actor = world.GetControlledCreature();
    actor->CarryHandCount = 0;
    actor->ThrowCharge = 0;
    const auto mode = world.GetGameMode();
    world.SetGameMode(WorldGameMode::Creative);
    CargoCreature = world.SpawnCreature(
        Ids[Index], glm::vec3(Base) + glm::vec3(0, .501f, 1.7f), "",
        CreatureSpawnSource::Qa);
    world.SetGameMode(mode);
    auto *target = world.GetCreature(CargoCreature);
    if (!target)
      throw std::runtime_error("Cannot spawn QA cargo creature: " + Ids[Index]);
    auto &inventory = target->GetInventory();
    inventory = UCreatureInventory{};
    inventory.SetItemDefinitions(world.GetItemDefinitionStorage());
    inventory.SetCreative(mode == WorldGameMode::Creative);
    InventoryEntryRef seed;
    seed.empty = false;
    seed.kind = InventoryEntryKind::Item;
    seed.Id = "seeds";
    seed.count = 1;
    inventory.Insert(seed);
    CargoHealth = target->GetVitals().health;
  }
  void ValidateCreature(UWorld &world)
  {
    auto *actor = world.GetControlledCreature();
    const auto *target = world.GetCreature(CargoCreature);
    const bool held = Stage == 1 || Stage == 2 || Stage == 4 || Stage == 5;
    Require(UWorldItemSystem::Instance().HasCargo(actor->GetId()) == held,
            "creature hand ownership follows the routed input");
    int seeds = actor->GetInventory().Count(InventoryEntryKind::Item, "seeds");
    if (target)
      seeds += target->GetInventory().Count(InventoryEntryKind::Item, "seeds");
    for (const auto &body : UWorldItemSystem::Instance().GetItems())
      if (!body.creatureId && body.stack.Id == "seeds")
        seeds += body.stack.count;
    Require(seeds == 1,
            "finite creature property survives carry/release/death");
    Report["frames"].back()["creature_present"] = target != nullptr;
    Report["frames"].back()["creature_health"] =
        target ? target->GetVitals().health : 0;
    if (Stage < 6)
      Require(
          target && target->GetId() == CargoCreature &&
              target->GetVitals().health == CargoHealth,
          "grab and gentle placement preserve the existing living creature");
    if (held)
    {
      Require(target && target->ExternalMotion,
              "held creature yields locomotion to the physical link");
      Require(actor->CarryHandCount == (Ids[Index] == "rat" ? 1 : 2),
              "small and larger prototypes use one and two hands");
      if (Request.value("perspective", "first") == "first")
        Require(FpWorldArms,
                "creature cargo uses shared world-skeleton FP arms");
      const auto contacts = TpContacts(world);
      Require(contacts.size() == size_t(actor->CarryHandCount),
              "creature palms are observed");
      for (const auto &contact : contacts)
        Require(contact.at("gap").get<float>() < .035f,
                "creature palm reaches its contact without stretching");
    }
    if (Stage == 7 && target && target->GetVitals().health > 0)
      Require(!target->ExternalMotion,
              "surviving creature returns to AI locomotion");
  }
  void SetItem(UWorld &world)
  {
    Stage = 0;
    Yaw = 90;
    Pitch = -12;
    auto &inv = world.GetControlledCreature()->GetInventory();
    inv = UCreatureInventory{};
    inv.SetItemDefinitions(world.GetItemDefinitionStorage());
    inv.SetCreative(Request.value("mode", "creative") != "survival");
    world.GetControlledCreature()->GetVitals().fatigue = 0;
    InventoryEntryRef entry;
    entry.empty = false;
    entry.kind = Subject == "block" ? InventoryEntryKind::Block
                                    : InventoryEntryKind::Item;
    entry.Id = Ids[Index];
    if (Subject == "creature")
    {
      PrepareCreature(world);
      ItemStarted = Clock::now();
      return;
    }
    entry.count = 1;
    if (Interaction == "use")
    {
      const auto *definition = world.GetItemDefinitionStorage()->Get(entry.Id);
      if (!definition || (!definition->Ranged.Enabled &&
                          definition->Use.Action != ItemUseActionKind::Eat &&
                          definition->Use.Action != ItemUseActionKind::Drink))
        throw std::runtime_error("Use capture supports food, drinks and bows");
      UseDuration =
          definition->Ranged.Enabled ? 1.1f : definition->Use.Duration;
      if (definition->StackMax > 1)
        entry.count = 3;
      auto &vitals = world.GetControlledCreature()->GetVitals();
      vitals.satiety = 20;
      vitals.thirst = 20;
      world.GetControlledCreature()->AdvanceInfluenceCooldown(10.f);
    }
    if (!Interaction.empty())
    {
      const auto *definition = world.GetItemDefinitionStorage()->Get(entry.Id);
      entry.wear = definition && definition->StackMax == 1 ? .37f : 0.f;
      if (entry.Id == "bucket" || entry.Id == "waterskin")
      {
        entry.contentsId = "water";
        entry.contentsUnits = entry.Id == "bucket" ? 1 : 3;
      }
    }
    inv.Insert(entry);
    inv.SetActiveSlot(0, 0);
    auto &physics = UWorldItemSystem::Instance();
    physics.Clear();
    if (RequireNaturalWorn || RequireNaturalLegacyWorn)
    {
      const auto *inserted = inv.GetActiveEntryRef();
      if (!inserted || inserted->empty || inserted->instanceId == 0 ||
          !inv.EquipArmor(0, *inserted, *world.GetItemDefinitionStorage(), true))
        throw std::runtime_error("Cannot equip the genuine head-armor source via ordinary armor admission");
      Original = inv.GetEquippedArmor(0);
      ItemStarted = Clock::now();
      return;
    }
    Original = *inv.GetActiveEntryRef();
    if (Request.value("hand", "right") == "left")
    {
      if (!Interaction.empty() ||
          !inv.EquipOffhand(Original, *world.GetItemDefinitionStorage()))
        throw std::runtime_error(
            "Offhand capture requires static item equipment");
    }
    if (Interaction == "use" &&
        world.GetItemDefinitionStorage()->Get(entry.Id)->Ranged.Enabled)
    {
      InventoryEntryRef ammo;
      ammo.empty = false;
      ammo.kind = InventoryEntryKind::Item;
      ammo.Id = "arrow";
      ammo.count = 3;
      inv.Insert(ammo);
      // Keep slot 2 empty: it is the real hotbar cancellation target.
      if (!inv.GetSlot(1).empty)
        inv.Move(1, 2);
    }
    if (Interaction.empty() && !RequireLegacyHeldCarrier)
      BodyId =
          physics.SpawnStack(glm::vec3(Base) + glm::vec3(-.55f, 1.1f, 2.1f),
                             entry, InventoryDomain::Creative);
    if (Interaction.empty() && !RequireLegacyHeldCarrier && !BodyId)
      throw std::runtime_error("Cannot spawn world presentation item");
    if (Interaction == "utility")
      PrepareUtility(world);
    ItemStarted = Clock::now();
  }
  UWorld &World;
  std::filesystem::path Path;
  nlohmann::json Request, Report, FpItems = nlohmann::json::array(),
                                  WorldItems = nlohmann::json::array();
  std::vector<std::string> Ids;
  size_t Index{0};
  int BodyId{0}, Stage{0};
  float Yaw{90}, Pitch{-12}, UseDuration{.8f};
  std::string Interaction, Subject;
  uint64_t CargoCreature{0};
  float CargoHealth{0}, UtilityWear{0};
  glm::ivec3 UtilityPosition{};
  bool UtilityPending{false};
  int UtilityDispatchWait{0};
  BlockId UtilityMaterial{BLOCK_AIR};
  std::shared_ptr<const BlockDefinitionCatalog> UtilityCatalog;
  InventoryEntryRef Original;
  glm::ivec3 Base{};
  Clock::time_point Started, ItemStarted;
  nlohmann::json PendingLegacyFp, PendingLegacyLoose, PendingLegacyHeldCarrier, PendingLegacyPhysicalCargo;
  nlohmann::json PendingNaturalWorn;
  std::unique_ptr<ItemSurfaceFieldFrame> ModernFpTool;
  std::unique_ptr<NativeFpToolOcclusion> ModernFpOcclusion;
  nlohmann::json PendingModernFpTool;
  nlohmann::json PendingFpHeldBlock;
  nlohmann::json PendingFpProcedural;
  std::unique_ptr<NativeSkinnedRatCapture> SkinnedRat;
  nlohmann::json PendingSkinnedRat;
  std::unique_ptr<NativeRigidWalkerCapture> RigidWalker;
  nlohmann::json PendingRigidWalker;
  uint64_t RenderFrameSequence{0};
  bool Ready{false}, Done{false}, FpContacts{false}, FpWorldArms{false};
  bool PinActor{true}, RequireLegacyFp{false}, RequireLegacyLoose{false};
  bool ObserveLegacyLoose{false}, RequireLegacyHeldCarrier{false};
  bool RequireLegacyHeldCarrierOcclusion{false};
  bool RequireLegacyPhysicalCargo{false};
  bool RequireNaturalWorn{false};
  bool RequireNaturalLegacyWorn{false};
  float FpRightGap{1e9f}, FpLeftGap{1e9f};
};
} // namespace cutum
