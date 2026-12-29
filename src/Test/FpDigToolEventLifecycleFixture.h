#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Render/Engine/ShaderManager.h"
#include "Test/Native/ItemPresentationQa.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace cutum::fp_dig_tool_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline Json ReadJson(const fs::path &path)
{
  std::ifstream input(path, std::ios::binary);
  return Json::parse(input);
}

inline Json Matrix(const glm::mat4 &value)
{
  auto result = Json::array();
  for (int col = 0; col < 4; ++col)
    for (int row = 0; row < 4; ++row)
      result.push_back(value[col][row]);
  return result;
}

inline Json Motion(const FpToolMotionAudit &motion)
{
  Json snapshot = nullptr;
  if (motion.Snapshot)
  {
    const auto &preset = *motion.Snapshot;
    const auto &arm = preset.Arm;
    auto keys = Json::object();
    const auto key = [&keys](const char *name, bool present, const float (&values)[2])
    {
      if (present)
        keys[name] = {values[0], values[1]};
    };
    key("rx_deg", arm.HasRx, arm.RxDeg);
    key("ry_deg", arm.HasRy, arm.RyDeg);
    key("rz_deg", arm.HasRz, arm.RzDeg);
    key("tx", arm.HasTx, arm.Tx);
    key("ty", arm.HasTy, arm.Ty);
    key("tz", arm.HasTz, arm.Tz);
    snapshot = {{"id", preset.Id}, {"duration", preset.Duration},
                {"easing", static_cast<int>(preset.Easing)}, {"hold_at_end", preset.HoldAtEnd},
                {"arm", std::move(keys)}};
  }
  return {{"active_item", std::string(motion.ActiveItem)}, {"preset_id", std::string(motion.PresetId)},
          {"snapshot", std::move(snapshot)}, {"animation", motion.Animation},
          {"duration", motion.Duration}, {"dig", motion.Dig}, {"dig_button", motion.DigButton},
          {"hold_at_end", motion.HoldAtEnd}, {"holding", motion.Holding},
          {"bob_phase", motion.BobPhase}, {"bob", {motion.Bob.x, motion.Bob.y}},
          {"wield_offset", {motion.WieldOffset.x, motion.WieldOffset.y}},
          {"last_angles", {motion.LastAngles.x, motion.LastAngles.y}},
          {"have_last_angles", motion.HaveLastAngles}, {"frame_dt", motion.FrameDt}};
}

inline void Run(const fs::path &repository, const fs::path &sealedFixture,
                const fs::path &reportPath, Json &report)
{
  constexpr int width = 1600, height = 900;
  constexpr uint64_t instance = 301;
  constexpr const char *itemId = "wood_pickaxe";
  const auto fixture = ReadJson(sealedFixture);
  Require(fixture.at("item") == itemId && fixture.at("schema") == "modern-fp-tool-reference-fixture.v1",
          "authoritative dig tool asset fixture");
  const auto asset = sealedFixture.parent_path() / fs::path(fixture.at("asset_root").get<std::string>());
  const auto model = asset / "model.gltf";
  const auto shippedItem = repository / "content/items/wood_pickaxe.json";
  const auto presetPath = repository / "content/item_visual_presets.json";
  const auto human = repository / "models/creatures/human";
  const auto skin = human / "textures/appearance_male_chestnut.png";
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  const auto definitions = owned / "definitions";
  const auto copiedSkin = owned / "creatures/human/textures/appearance_male_chestnut.png";
  Require(fs::create_directory(owned), "dig tool fixture requires a fresh owned directory");
  fs::create_directories(definitions);
  fs::create_directories(copiedSkin.parent_path());
  Require(fs::copy_file(skin, copiedSkin), "load real staged human atlas bytes");
  auto itemJson = ReadJson(shippedItem);
  Require(itemJson.at("visual").at("swing").at("dig") == "dig_tool", "shipped authored dig preset");
  itemJson["model"] = model.generic_string();
  const auto stagedItem = definitions / "wood_pickaxe.json";
  {
    std::ofstream output(stagedItem, std::ios::binary);
    output << itemJson.dump(2) << '\n';
    output.close();
    Require(output.good(), "write isolated item resource definition");
  }
  report["assets"] = {{"fixture", sealedFixture.generic_string()}, {"item_definition", shippedItem.generic_string()},
                      {"staged_item_definition", stagedItem.generic_string()}, {"preset", presetPath.generic_string()},
                      {"species_definition", (human / "creature.json").generic_string()},
                      {"skin_source", skin.generic_string()}, {"staged_skin", copiedSkin.generic_string()}};

  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  auto items = std::make_shared<UItemDefinitionStorage>();
  items->Load(definitions.string());
  Require(items->LoadVisualPresets(presetPath.string()) &&
              items->Get(itemId) && items->VisualPresets().Get("dig_tool"),
          "actual local item and preset owner");
  UCreatureDefinitionStorage species;
  Require(species.LoadFile((human / "creature.json").string()), "actual authored human species");
  USkinDefinitionStorage skins;
  auto appearance = std::make_shared<ResolvedCreatureAppearance>(
      ResolveCreatureAppearance(species, skins, "human", "", HumanAppearance{}));
  auto textures = std::make_shared<UCreatureTextureStorage>();
  Require(textures->LoadFromCreatureAndSkinRoots((owned / "creatures").string(), "") &&
              textures->GetTexture("human/appearance_male_chestnut") != 0,
          "actual human skin atlas uploaded");
  auto shaders = std::make_shared<UShaderManager>();
  UFpViewmodelRenderer renderer(items, nullptr, nullptr, textures, shaders);
  Require(renderer.Initialize(), "standalone authored FP renderer initializes");
  UItemQaTarget target(width, height);

  InventoryEntryRef entry;
  entry.empty = false;
  entry.kind = InventoryEntryKind::Item;
  entry.Id = itemId;
  entry.count = 1;
  entry.instanceId = instance;
  FpViewmodelDrawParams params;
  params.TargetFramebuffer = target.Fbo;
  params.FramebufferW = width;
  params.FramebufferH = height;
  params.Active = &entry;
  params.SpeciesId = "human";
  params.Definition = species.Get("human");
  params.Appearance = appearance;
  params.LightLegacyWorldItem = true;
  params.ActorId = 41;
  params.WorldGeneration = 13;
  report["render_inputs"] = {{"extent", {width, height}}, {"actor", params.ActorId},
                              {"world_generation", params.WorldGeneration}, {"item_instance", instance},
                              {"item_id", itemId}, {"hand", "right"},
                              {"offhand", false}, {"carry_hands", params.CarryHands},
                              {"use_phase", params.ItemUsePhase}, {"bow_charge", params.BowCharge}};
  report["standalone_gameplay_dispatch"] = "DIRECT_RENDERER_API";
  report["motion_observer_inline_bytes"] = sizeof(FpToolMotionAudit);
  report["frames"] = Json::array();
  report["retirement"] = Json::array();
  renderer.SetActiveItemHint(itemId);
  const auto advance = [&](float dt)
  {
    renderer.Update(dt, 90.f, -12.f, 0.f);
    return Json{{"dt", dt}, {"yaw", 90}, {"pitch", -12}, {"speed", 0}};
  };
  const auto draw = [&](const char *phase, const Json &input)
  {
    target.Bind();
    FpViewmodelDrawAudit observed;
    FpToolOcclusionAudit geometry;
    ItemSurfaceFieldFrame material;
    observed.MainHandField = &material;
    observed.ToolOcclusion = &geometry;
    params.Audit = &observed;
    const auto motion = Motion(renderer.InspectToolMotionForQa());
    renderer.DrawWorldOverlay(params);
    const auto glError = glGetError();
    params.Audit = nullptr;
    auto arms = Json::array();
    for (const auto &arm : geometry.Arms)
      arms.push_back({{"hand", arm.Left ? "left" : "right"}, {"bone", arm.Bone},
                      {"cube", arm.Cube}, {"indices", arm.Indices}, {"mesh_hash", arm.MeshHash},
                      {"program", arm.Program}, {"texture", arm.Texture},
                      {"mvp_location", arm.MvpLocation}, {"bound_mvp", Matrix(arm.BoundMvp)}});
    auto itemsDrawn = Json::array();
    for (const auto &item : material.Draws)
      itemsDrawn.push_back({{"primitive", item.Primitive}, {"node", item.Node},
                            {"material", item.Material}, {"indices", item.Indices},
                            {"program", item.Program}, {"texture", item.Texture},
                            {"uniforms_present", item.UniformsPresent},
                            {"model", Matrix(item.Model)}, {"mvp", Matrix(item.Mvp)}});
    auto &frames = report["frames"];
    const FpItemDrawAudit *held = observed.Items.size() == 1 ? &observed.Items.front() : nullptr;
    frames.push_back(
        {{"ordinal", frames.size()}, {"phase", phase}, {"input", input}, {"motion", motion},
         {"actor", params.ActorId}, {"world_generation", params.WorldGeneration},
         {"item_instance", observed.MainHandInstance}, {"tool_model", material.ModelPath.generic_string()},
         {"tool_matching_requests", material.MatchingRequests}, {"actual_fp_item_count", observed.Items.size()},
         {"actual_tool", held ? Json{{"id", held->Id}, {"hand", held->Left ? "left" : "right"},
                                      {"visible_primitives", held->VisiblePrimitives}}
                              : Json(nullptr)},
         {"legacy_item_count", observed.LegacyItems.size()}, {"gl_error", glError},
         {"applied_branch", {{"animation", geometry.Animation}, {"dig", geometry.Dig},
                             {"has_animation", geometry.HasAnimation}, {"use_held", geometry.UseHeld},
                             {"offhand_active", geometry.OffhandActive}, {"authored_bow", geometry.AuthoredBow},
                             {"carry_hands", geometry.CarryHands}, {"use_phase", geometry.UsePhase},
                             {"throw_charge", geometry.ThrowCharge}, {"bow_charge", geometry.BowCharge},
                             {"bow_weight", geometry.BowWeight}}},
         {"arm_asset", {{"species", geometry.Species}, {"source_directory", geometry.ArmDirectory},
                        {"source_file", geometry.ArmFile}, {"geometry", geometry.Geometry},
                        {"appearance", geometry.Appearance}, {"backend", geometry.Backend},
                        {"has_source", geometry.HasArmSource}, {"skin_texture", observed.SkinTexture}}},
         {"arms", std::move(arms)}, {"tools", std::move(itemsDrawn)}});
    Require(glError == GL_NO_ERROR && geometry.HasArmSource && geometry.Arms.size() == 6 &&
                material.Draws.size() == 5 && material.MatchingRequests == 1 &&
                observed.MainHandInstance == instance,
            "actual authored six-arm and five-tool draw issues with no GL error");
  };

  draw("baseline", advance(0.f));
  renderer.NotifySwing(FpSwingKind::Dig);
  draw("active-quarter", advance(.07f));
  draw("active-half", advance(.07f));
  const auto before = Motion(renderer.InspectToolMotionForQa());
  renderer.NotifySwing(FpSwingKind::Dig);
  const auto after = Motion(renderer.InspectToolMotionForQa());
  report["duplicate_dig"] = {{"after_ordinal", 2}, {"before", before}, {"after", after}};
  Require(before == after, "duplicate dig during the active preset must preserve the motion owner");
  draw("active-three-quarters", advance(.07f));
  draw("first-post-expiry", advance(.08f));
  for (size_t i = 0; i < 3; ++i)
  {
    const auto input = advance(.10f);
    report["retirement"].push_back({{"ordinal", i}, {"input", input},
                                     {"motion", Motion(renderer.InspectToolMotionForQa())}});
  }
  const auto terminal = renderer.InspectToolMotionForQa();
  Require(terminal.Animation == -1.f && terminal.Dig == -1.f && terminal.DigButton == -1 &&
              !terminal.Snapshot, "authored and fallback clocks retire in the same event");
}
} // namespace cutum::fp_dig_tool_fixture
