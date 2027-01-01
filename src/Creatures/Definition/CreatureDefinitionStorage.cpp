#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Core/Json/JsonVec.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Core/Sort/CatalogSortUtil.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Stats/CreatureStatsDefaults.h"
#include "Creatures/Stats/CreatureStatsJson.h"
#include "Creatures/Visual/CreatureRigidModelLoader.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

namespace
{



CreatureAnimationClipDef ReadClipDef(const nlohmann::json &clipJson)
{
  CreatureAnimationClipDef clip;
  // "start"/"end" sub-ranges in creature.json clips are accepted but
  // intentionally ignored: clips always play whole-file (audit V14).
  clip.loop = clipJson.value("loop", clip.loop);
  clip.speed = clipJson.value("speed", clip.speed);
  clip.groundDistancePerCycle=clipJson.value("ground_distance_per_cycle",0.f);
  if(!std::isfinite(clip.groundDistancePerCycle) || clip.groundDistancePerCycle<0.f ||
     (clip.groundDistancePerCycle>0.f && !clip.loop))
    throw std::runtime_error("ground_distance_per_cycle requires a finite nonnegative distance and a looped clip");
  return clip;
}

} // namespace

void UCreatureDefinitionStorage::InspectVisualAssets(VisualAssetCensus &census, VisualAssetOwner owner) const
{
  const std::shared_lock lock(DefinitionsMutex);
  for (const auto &entry : Definitions)
    census.Add(entry.second.visual.RigidParts, owner);
}

void UCreatureDefinitionStorage::Load(const std::string &folder)
{
  {
    std::unique_lock lock(DefinitionsMutex);
    Definitions.clear();
      Revision.fetch_add(1, std::memory_order_relaxed);
  }
  if (!std::filesystem::exists(folder))
  {
    return;
  }
  for (const auto &entry : std::filesystem::directory_iterator(folder))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    const std::filesystem::path jsonPath = entry.path() / "creature.json";
    if (std::filesystem::exists(jsonPath))
    {
      LoadFile(jsonPath.string());
    }
  }
  std::cout << "UCreatureDefinitionStorage: loaded " << Count()
            << " definitions" << std::endl;
}

void UCreatureDefinitionStorage::LoadOverlay(const std::string &folder)
{
  if (!std::filesystem::exists(folder))
  {
    return;
  }
  size_t overlayCount = 0;
  for (const auto &entry : std::filesystem::directory_iterator(folder))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    const std::filesystem::path jsonPath = entry.path() / "creature.json";
    if (std::filesystem::exists(jsonPath) && LoadFile(jsonPath.string()))
    {
      ++overlayCount;
    }
    const auto textures=entry.path()/"textures";
    const auto layers=entry.path()/"layers";
    if(std::filesystem::is_regular_file(textures/"diffuse.png")) {
      const bool newAtlases=
          std::filesystem::is_regular_file(textures/"appearance_male_chestnut.png") ||
          std::filesystem::is_regular_file(textures/"appearance_female_chestnut.png") ||
          std::filesystem::is_regular_file(layers/"base"/"male_skin.png");
      std::unique_lock lock(DefinitionsMutex);
      const auto found=Definitions.find(entry.path().filename().string());
      if(found!=Definitions.end() && (found->first=="human" || found->first=="bot")) {
        found->second.visual.humanAppearanceEnabled=newAtlases;
        Revision.fetch_add(1,std::memory_order_relaxed);
      }
    }
  }
  if (overlayCount > 0)
  {
    std::cout << "UCreatureDefinitionStorage: overlay " << overlayCount
              << " definition(s) from " << folder << std::endl;
  }
}

namespace
{

void ParseVisualSpec(const nlohmann::json &vis, CreatureDefinition &def,
                      const std::string &path)
{
  def.visual.sourceDirectory=std::filesystem::absolute(path).parent_path().lexically_normal().string();
  def.visual.backend = vis.value("backend", def.visual.backend);
  def.visual.fallbackBackend = vis.value("fallback_backend", "");
  const CreatureVisualBackend parsedBackend =
      ParseCreatureVisualBackend(def.visual.backend);
  def.visual.backend = ToString(parsedBackend);
  def.visual.modelYawOffsetDeg = vis.value("model_yaw_offset_deg", 0.f);
  def.visual.textureLayout =
      vis.value("texture_layout", def.visual.textureLayout);
  def.visual.defaultTextureKey =
      vis.value("default_texture", def.visual.defaultTextureKey);
  def.visual.rigidModelPath = vis.value("rigid_model", "");
  if (vis.contains("icon") && vis["icon"].is_object())
  {
    const auto &icon = vis["icon"];
    def.visual.iconMode = icon.value("mode", def.visual.iconMode);
    def.visual.wireframeColor =
        ReadVec4(icon.value("color", nlohmann::json::array()),
                 def.visual.wireframeColor);
  }
  if (vis.contains("animation") && vis["animation"].is_object())
  {
    const auto &anim = vis["animation"];
    def.visual.Animation.walkCycleHz =
        anim.value("walk_cycle_hz", def.visual.Animation.walkCycleHz);
    def.visual.Animation.legSwingDeg =
        anim.value("leg_swing_deg", def.visual.Animation.legSwingDeg);
    def.visual.Animation.armSwingDeg =
        anim.value("arm_swing_deg", def.visual.Animation.armSwingDeg);
    def.visual.Animation.flyBodyPitchDeg = anim.value(
        "fly_body_pitch_deg", def.visual.Animation.flyBodyPitchDeg);
    def.visual.Animation.bodyBobBlocks =
        anim.value("body_bob_blocks", def.visual.Animation.bodyBobBlocks);
    def.visual.Animation.tailSwingDeg =
        anim.value("tail_swing_deg", def.visual.Animation.tailSwingDeg);
    def.visual.Animation.runSpeedMultiplier = anim.value(
        "run_speed_multiplier", def.visual.Animation.runSpeedMultiplier);
    def.visual.Animation.crouchLegBendDeg = anim.value(
        "crouch_leg_bend_deg", def.visual.Animation.crouchLegBendDeg);
    def.visual.Animation.wingIdleSwingDeg = anim.value(
        "wing_idle_swing_deg", def.visual.Animation.wingIdleSwingDeg);
    def.visual.Animation.lookAtDeg =
        anim.value("look_at_deg", def.visual.Animation.lookAtDeg);
    if (anim.contains("clips") && anim["clips"].is_object())
    {
      for (const auto &[clipId, clipJson] : anim["clips"].items())
      {
        if (clipJson.is_object())
        {
          auto clip=ReadClipDef(clipJson);
          if(clip.groundDistancePerCycle>0.f && parsedBackend!=CreatureVisualBackend::GltfSkeleton)
            throw std::runtime_error("ground_distance_per_cycle currently requires gltf_skeleton");
          def.visual.Animation.clips[clipId] = clip;
        }
      }
    }
    if (anim.contains("state_map") && anim["state_map"].is_object())
    {
      for (const auto &[stateName, clipId] : anim["state_map"].items())
      {
        if (clipId.is_string())
        {
          def.visual.Animation.stateMap[stateName] =
              clipId.get<std::string>();
        }
      }
    }
  }
  if (vis.contains("gltf") && vis["gltf"].is_object())
  {
    const auto &gltf = vis["gltf"];
    def.visual.gltf.modelPath = gltf.value("model", "");
    def.visual.gltf.modelScale = gltf.value("model_scale", 1.f);
    def.visual.gltf.modelYawOffsetDeg =
        gltf.value("model_yaw_offset_deg", 0.f);
    def.visual.gltf.modelOffsetY = gltf.value("model_offset_y", 0.f);
    if (gltf.contains("textures") && gltf["textures"].is_array())
    {
      for (const auto &tex : gltf["textures"])
      {
        if (tex.is_string())
        {
          def.visual.gltf.texturePaths.push_back(tex.get<std::string>());
        }
      }
    }
    if (gltf.contains("model_yaw_offset_deg"))
    {
      def.visual.modelYawOffsetDeg = def.visual.gltf.modelYawOffsetDeg;
    }
  }
  if (vis.contains("rig") && vis["rig"].is_object())
  {
    const auto &rig = vis["rig"];
    def.visual.rig.templateId =
        rig.value("template", def.visual.rig.templateId);
    // rig.parts[] in creature.json listed part ids that nothing read;
    // it is accepted but ignored (audit V14).
  }
  if (vis.contains("sprite") && vis["sprite"].is_object())
  {
    const auto &sprite = vis["sprite"];
    def.visual.sprite.billboard = sprite.value("billboard", false);
    if (sprite.contains("emissive_tint") &&
        sprite["emissive_tint"].is_array())
    {
      const auto &t = sprite["emissive_tint"];
      if (t.size() >= 4)
      {
        def.visual.sprite.emissiveTint =
            glm::vec4(t[0].get<float>(), t[1].get<float>(),
                      t[2].get<float>(), t[3].get<float>());
      }
      else if (t.size() >= 3)
      {
        def.visual.sprite.emissiveTint = glm::vec4(
            t[0].get<float>(), t[1].get<float>(), t[2].get<float>(), 1.f);
      }
    }
  }
  if (vis.contains("parts") && vis["parts"].is_array())
  {
    for (const auto &partJson : vis["parts"])
    {
      CreatureVisualPartDef part;
      part.Id = partJson.value("id", "");
      part.textureStem =
          partJson.value("texture", def.visual.defaultTextureKey);
      if (part.textureStem.empty())
      {
        part.textureStem = "body";
      }
      part.offsetBlocks =
          ReadVec3(partJson.value("offset", nlohmann::json::array()),
                   part.offsetBlocks);
      part.sizeBlocks = ReadVec3(
          partJson.value("size", nlohmann::json::array()), part.sizeBlocks);
      part.HasPivot = partJson.contains("pivot");
      if (part.HasPivot)
      {
        part.PivotBlocks =
            ReadVec3(partJson.value("pivot", nlohmann::json::array()),
                     part.PivotBlocks);
      }
      part.LimbKind = partJson.value("limb", "");
      part.LimbAxis = partJson.value("limb_axis", "x");
      def.visual.Parts.push_back(part);
    }
  }
  if (!def.visual.rigidModelPath.empty())
  {
    const std::string speciesDir =
        std::filesystem::path(path).parent_path().string();
    def.visual.RigidParts = CreatureRigidModelCache::Instance().LoadParts(
        speciesDir, def.visual.rigidModelPath);
    if (def.visual.RigidParts)
      CreatureRigidModelParts{}.swap(def.visual.Parts);
  }
  if (vis.contains("geometry") || vis.contains("geometry_file") ||
      vis.contains("animation_profile"))
  {
    def.visual.boneSkeleton.geometryId = vis.value("geometry", "");
    def.visual.boneSkeleton.geometryFile =
        vis.value("geometry_file", def.visual.boneSkeleton.geometryFile);
    def.visual.boneSkeleton.textureStem =
        vis.value("texture", def.visual.boneSkeleton.textureStem);
    def.visual.boneSkeleton.animationProfile =
        vis.value("animation_profile", "");
  }
  if (parsedBackend == CreatureVisualBackend::GltfSkeleton &&
      def.visual.gltf.modelPath.empty())
  {
    std::cerr << "UCreatureDefinitionStorage: " << path
              << ": gltf_skeleton without visual.gltf.model for " << def.Id
              << std::endl;
  }
  if (parsedBackend == CreatureVisualBackend::BoneSkeleton &&
      def.visual.boneSkeleton.geometryId.empty())
  {
    std::cerr << "UCreatureDefinitionStorage: " << path
              << ": bone_skeleton without visual.geometry for " << def.Id
              << std::endl;
  }
}

} // namespace

bool UCreatureDefinitionStorage::LoadFile(const std::string &path)
{
  CreatureDefinition def;
  try
  {
    std::ifstream file(path);
    if (!file.is_open())
    {
      return false;
    }
    nlohmann::json data;
    file >> data;
    def.Id = data.value("id", "");
    if (def.Id.empty())
    {
      return false;
    }
    def.displayName = data.value("display_name", def.Id);
    if (data.contains("catalog") && data["catalog"].is_object())
    {
      const auto &catalog = data["catalog"];
      if (catalog.contains("tags") && catalog["tags"].is_array())
      {
        for (const auto &tag : catalog["tags"])
        {
          if (tag.is_string())
          {
            def.catalog.tags.push_back(tag.get<std::string>());
          }
        }
      }
      def.catalog.spawnable = catalog.value("spawnable", false);
      def.catalog.naturalSpawnable =
          catalog.value("natural_spawnable", false);
      def.catalog.spawnWeight =
          std::max(0.0f, catalog.value("spawn_weight", 1.0f));
      def.catalog.spawnGroupMin =
          std::max(1, catalog.value("spawn_group_min", 1));
      def.catalog.spawnGroupMax = std::max(
          def.catalog.spawnGroupMin,
          catalog.value("spawn_group_max", def.catalog.spawnGroupMin));
      def.catalog.sortOrder = catalog.value("sort_order", 0);
      if (catalog.contains("spawn_biomes") && catalog["spawn_biomes"].is_array())
      {
        for (const auto &biome : catalog["spawn_biomes"])
        {
          if (biome.is_string())
          {
            def.catalog.spawnBiomes.push_back(biome.get<std::string>());
          }
        }
      }
      def.catalog.activeTime =
          ParseCreatureActiveTime(catalog.value("active_time", "any"));
    }
    def.role = ParseCreatureRole(data.value("role", ""));
    if (data.contains("bounds"))
    {
      const auto &b = data["bounds"];
      def.bounds.restSizeBlocks = ReadVec3(
          b.value("rest", nlohmann::json::array()), def.bounds.restSizeBlocks);
      def.bounds.maxSizeBlocks = ReadVec3(
          b.value("max", nlohmann::json::array()), def.bounds.maxSizeBlocks);
      def.bounds.minSizeBlocks = ReadVec3(
          b.value("min", nlohmann::json::array()), def.bounds.minSizeBlocks);
    }
    def.eyeHeight = data.value("eye_height", def.eyeHeight);
    // An eye above the collision box puts the possessed camera inside the
    // blocks over a tunnel the body fits through.
    if (def.bounds.restSizeBlocks.y > 0.0f &&
        def.eyeHeight > def.bounds.restSizeBlocks.y)
    {
      def.eyeHeight = def.bounds.restSizeBlocks.y * 0.92f;
    }
    def.locomotionArchetype = ParseLocomotionArchetype(
        data.value("locomotion_archetype", "terrestrial_biped"));
    def.habitat = ParseCreatureHabitat(data.value("habitat", "terrestrial"));
    def.behavior.Id = data.value("behavior", def.behavior.Id);
    // A sitting bird always took off when the player came near.
    def.ecology.wariness = def.habitat == CreatureHabitat::Aerial ? 6.f : 0.f;
    if (data.contains("ecology") && data["ecology"].is_object())
    {
      const auto &eco = data["ecology"];
      def.ecology.outOfHabitatSec =
          std::max(0.f, eco.value("out_of_habitat_sec", 0.f));
      def.ecology.fireproof = eco.value("fireproof", false);
      const std::string motion = eco.value("land_motion", "flop");
      def.ecology.landMotion = motion == "walk"    ? CreatureLandMotion::Walk
                               : motion == "still" ? CreatureLandMotion::Still
                                                   : CreatureLandMotion::Flop;
      def.ecology.altitudeMin =
          std::max(0.5f, eco.value("altitude_min", def.ecology.altitudeMin));
      def.ecology.altitudeMax = std::max(
          def.ecology.altitudeMin,
          eco.value("altitude_max", def.ecology.altitudeMax));
      def.ecology.perches = eco.value("perches", def.ecology.perches);
      def.ecology.groupMax = std::max(1, eco.value("group_max", 1));
      def.ecology.wariness =
          std::max(0.f, eco.value("wariness", def.ecology.wariness));
      def.ecology.tameable = eco.value("tameable", false);
      def.ecology.guards = eco.value("guards", false);
      const std::string temper = eco.value("temper", "timid");
      def.ecology.temper = temper == "bold" ? CreatureTemper::Bold
                           : temper == "fights_back"
                               ? CreatureTemper::FightsBack
                               : CreatureTemper::Timid;
      CreatureDiet diet;
      diet.plants = eco.value("diet", std::vector<std::string>{});
      diet.prey = eco.value("prey", std::vector<std::string>{});
      diet.hungerSec = std::max(
          60.f, eco.value("hunger_sec", diet.prey.empty() ? 600.f : 960.f));
      diet.huntSpeed =
          std::clamp(eco.value("hunt_speed", diet.huntSpeed), 0.5f, 3.f);
      if (!diet.plants.empty() || !diet.prey.empty())
      {
        def.ecology.diet = std::make_shared<const CreatureDiet>(std::move(diet));
      }
    }
    if (data.contains("behavior_params") && data["behavior_params"].is_object())
    {
      const auto &bp = data["behavior_params"];
      def.behavior.moveSpeed = bp.value("move_speed", def.behavior.moveSpeed);
      def.behavior.wanderIntervalMin =
          bp.value("wander_interval_min", def.behavior.wanderIntervalMin);
      def.behavior.wanderIntervalMax =
          bp.value("wander_interval_max", def.behavior.wanderIntervalMax);
      def.behavior.wanderPauseMin =
          bp.value("wander_pause_min", def.behavior.wanderPauseMin);
      def.behavior.wanderPauseMax =
          bp.value("wander_pause_max", def.behavior.wanderPauseMax);
      def.behavior.fleeRadius =
          bp.value("flee_radius", def.behavior.fleeRadius);
      def.behavior.fleeSpeedMultiplier =
          bp.value("flee_speed_multiplier", def.behavior.fleeSpeedMultiplier);
      def.behavior.safeDistance =
          bp.value("safe_distance", def.behavior.safeDistance);
      def.behavior.aggroRadius =
          bp.value("aggro_radius", def.behavior.aggroRadius);
      def.behavior.attackRange =
          bp.value("attack_range", def.behavior.attackRange);
      def.behavior.attackCooldown =
          bp.value("attack_cooldown", def.behavior.attackCooldown);
    }
    {
      const auto tmpl = CreatureStatsDefaults::For(
          def.role, def.catalog.tags, def.habitat, def.Id);
      def.stats.vitalsTemplate = tmpl.vitals;
      def.stats.attributes = tmpl.attributes;
      def.stats.needsTick = tmpl.needsTick;
      if (data.contains("vitals") && data["vitals"].is_object())
      {
        def.stats.hasVitalsOverride = true;
        CreatureStatsJson::ReadVitalsTemplate(data["vitals"],
                                              def.stats.vitalsTemplate);
        def.stats.vitalsTemplate.ClampCurrents();
        def.stats.vitalsTemplate.FillFull();
      }
      if (data.contains("attributes") && data["attributes"].is_object())
      {
        def.stats.hasAttributesOverride = true;
        CreatureStatsJson::ReadAttributes(data["attributes"],
                                          def.stats.attributes);
      }
      if (def.role == CreatureRole::ControlledDefault ||
          def.role == CreatureRole::Bot)
      {
        def.stats.needsTick = true;
      }
      if (data.contains("armor_groups") && data["armor_groups"].is_object())
      {
        def.stats.hasArmorGroupsOverride = true;
        def.stats.armorGroups.Ratings.clear();
        for (auto it = data["armor_groups"].begin();
             it != data["armor_groups"].end(); ++it)
        {
          if (it.value().is_number_integer() ||
              it.value().is_number_unsigned())
          {
            def.stats.armorGroups.Ratings[it.key()] = it.value().get<int>();
          }
        }
        if (def.stats.armorGroups.Ratings.empty())
        {
          def.stats.armorGroups = ArmorGroups::DefaultFleshy();
        }
      }
      if (data.contains("bare_hand") && data["bare_hand"].is_object())
      {
        const auto &bh = data["bare_hand"];
        def.stats.bareHand.hasOverride = true;
        def.stats.bareHand.fullPunchInterval =
            bh.value("full_punch_interval", 0.5f);
        if (bh.contains("damage") && bh["damage"].is_object())
        {
          def.stats.bareHand.fleshyDamage =
              bh["damage"].value("fleshy", bh["damage"].value("melee", 0));
        }
        else
        {
          def.stats.bareHand.fleshyDamage = bh.value("fleshy", 0);
        }
      }
      def.capabilities = CreatureCapabilities::DefaultsForRole(def.role);
      if (data.contains("capabilities") && data["capabilities"].is_object())
      {
        const auto &caps = data["capabilities"];
        def.capabilities.canUseInventory =
            caps.value("can_use_inventory", def.capabilities.canUseInventory);
        def.capabilities.canDig =
            caps.value("can_dig", def.capabilities.canDig);
        def.capabilities.canPlaceBlocks =
            caps.value("can_place_blocks", def.capabilities.canPlaceBlocks);
        def.capabilities.canUseTools =
            caps.value("can_use_tools", def.capabilities.canUseTools);
        def.capabilities.canShootRanged =
            caps.value("can_shoot_ranged", def.capabilities.canShootRanged);
        def.capabilities.canThrow =
            caps.value("can_throw", def.capabilities.canThrow);
        def.capabilities.canBlockShield =
            caps.value("can_block_shield", def.capabilities.canBlockShield);
        def.capabilities.canCraft =
            caps.value("can_craft", def.capabilities.canCraft);
        def.capabilities.canPickupItems =
            caps.value("can_pickup_items", def.capabilities.canPickupItems);
        def.capabilities.canCarryPhysical =
            caps.value("can_carry_physical", def.capabilities.canCarryPhysical);
        def.capabilities.canOpenDoors =
            caps.value("can_open_doors", def.capabilities.canOpenDoors);
        def.capabilities.canFish =
            caps.value("can_fish", def.capabilities.canFish);
        def.capabilities.canInteractSocial =
            caps.value("can_interact_social",
                       def.capabilities.canInteractSocial);
      }
    }
    if (data.contains("locomotion"))
    {
      const auto &loc = data["locomotion"];
      def.locomotion.canFly = loc.value("can_fly", true);
      def.locomotion.canCrouch = loc.value("can_crouch", true);
      def.locomotion.neutralBuoyancy = loc.value("neutral_buoyancy", false);
      def.locomotion.canJump = loc.value("can_jump", true);
      def.locomotion.canSprint = loc.value("can_sprint", true);
      def.locomotion.jumpHeightBlocks =
          loc.value("jump_height", def.locomotion.jumpHeightBlocks);
      const bool hasWalkSpeed = loc.contains("walk_speed");
      def.locomotion.walkSpeed =
          loc.value("walk_speed", hasWalkSpeed ? def.locomotion.walkSpeed
                                               : def.behavior.moveSpeed);
      def.locomotion.sprintSpeedMultiplier =
          loc.value("sprint_speed_multiplier", 1.3f);
      def.locomotion.crouchSpeedMultiplier =
          loc.value("crouch_speed_multiplier", 0.3f);
      if (loc.contains("fly_speed_multiplier"))
      {
        def.locomotion.flySpeedMultiplier =
            loc.value("fly_speed_multiplier", 2.0f);
      }
      else
      {
        const float flySpeedAbs =
            loc.value("fly_speed", def.locomotion.walkSpeed);
        def.locomotion.flySpeedMultiplier =
            def.locomotion.walkSpeed > 0.01f
                ? flySpeedAbs / def.locomotion.walkSpeed
                : 2.0f;
      }
      def.locomotion.flySpeed =
          def.locomotion.walkSpeed * def.locomotion.flySpeedMultiplier;
    }
    else
    {
      def.locomotion.walkSpeed = def.behavior.moveSpeed;
      def.locomotion.flySpeedMultiplier = 1.0f;
      def.locomotion.flySpeed = def.locomotion.walkSpeed;
    }
    if (data.contains("visual") && data["visual"].is_object())
    {
      ParseVisualSpec(data["visual"], def, path);
    }
    if (data.contains("drops") && data["drops"].is_array())
    {
      for (const auto &entry : data["drops"])
      {
        if (!entry.is_object())
        {
          continue;
        }
        CreatureDropEntry drop;
        drop.itemId = entry.value("id", entry.value("item", ""));
        drop.count = std::max(1, entry.value("count", 1));
        if (!drop.itemId.empty())
        {
          def.drops.push_back(std::move(drop));
        }
      }
    }
    std::unique_lock lock(DefinitionsMutex);
    Definitions[def.Id] = std::move(def);
    Revision.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  catch (const std::exception &e)
  {
    std::cerr << "UCreatureDefinitionStorage: " << path << ": " << e.what()
              << std::endl;
    return false;
  }
}

const CreatureDefinition *
UCreatureDefinitionStorage::Get(const std::string &Id) const
{
  std::shared_lock lock(DefinitionsMutex);
  const auto it = Definitions.find(Id);
  if (it == Definitions.end())
  {
    return nullptr;
  }
  return &it->second;
}

size_t UCreatureDefinitionStorage::Count() const
{
  std::shared_lock lock(DefinitionsMutex);
  return Definitions.size();
}

std::vector<std::string> UCreatureDefinitionStorage::ListAllIds() const
{
  std::shared_lock lock(DefinitionsMutex);
  std::vector<std::string> ids;
  ids.reserve(Definitions.size());
  for (const auto &[Id, def] : Definitions)
  {
    (void)def;
    ids.push_back(Id);
  }
  SortDefinitionIdsByCatalogOrder(
      ids,
      [&defs = Definitions](const std::string &id) -> int
      {
        const auto it = defs.find(id);
        return it != defs.end() ? it->second.catalog.sortOrder : 0;
      });
  return ids;
}

std::vector<std::string> UCreatureDefinitionStorage::ListSpawnable() const
{
  std::shared_lock lock(DefinitionsMutex);
  std::vector<std::string> ids;
  for (const auto &[Id, def] : Definitions)
  {
    if (def.catalog.spawnable)
    {
      ids.push_back(Id);
    }
  }
  SortDefinitionIdsByCatalogOrder(
      ids,
      [&defs = Definitions](const std::string &id) -> int
      {
        const auto it = defs.find(id);
        return it != defs.end() ? it->second.catalog.sortOrder : 0;
      });
  return ids;
}

std::string UCreatureDefinitionStorage::GetControlledDefaultSpeciesId() const
{
  std::shared_lock lock(DefinitionsMutex);
  for (const auto &[Id, def] : Definitions)
  {
    if (def.role == CreatureRole::ControlledDefault)
    {
      return Id;
    }
  }
  return {};
}

} // namespace cutum
