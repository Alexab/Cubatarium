#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Test/LegacyLooseQueueFixture.h"
#include "World/Lighting/IULightingPipeline.h"
#include <array>
#include <chrono>
#include <limits>

namespace cutum::legacy_cargo_light_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;
using legacy_loose_queue_fixture::Require;
using legacy_loose_queue_fixture::SceneProviderTrace;

inline Json Vec(glm::vec3 v) { return Json::array({v.x, v.y, v.z}); }
inline Json Cell(glm::ivec3 v) { return Json::array({v.x, v.y, v.z}); }
inline Json Pair(glm::vec2 v) { return Json::array({v.x, v.y}); }

inline Json ReadJson(const fs::path &path)
{
  std::ifstream input(path);
  return Json::parse(input);
}

inline fs::path StageAssets(const fs::path &root, const fs::path &report_path,
                            Json &report)
{
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto assets = report_path.parent_path() /
      (report_path.stem().string() + "-cargo-assets-" + std::to_string(stamp));
  const auto source = root / "models/items/raw_meat/_itemgen_reference";
  const auto model = assets / "model.gltf";
  Require(fs::create_directory(assets) && fs::create_directory(assets / "textures") &&
              fs::create_directory(assets / "definitions"), "cargo fixture owns fresh asset folders");
  Require(fs::copy_file(source / "model.gltf", model) &&
              fs::copy_file(source / "model.bin", assets / "model.bin"),
          "cargo fixture preserves genuine authored legacy geometry");
  const std::array<unsigned char, 16> pixels{192,128,64,255, 192,128,64,255,
                                            192,128,64,255, 192,128,64,255};
  Require(stbi_write_png((assets / "textures/diffuse.png").string().c_str(),
                         2, 2, 4, pixels.data(), 8) == 1, "cargo uses the authored neutral atlas");
  auto definition = ReadJson(root / "content/items/raw_meat.json");
  definition["model"] = model.generic_string();
  std::ofstream item(assets / "definitions/raw_meat.json");
  item << definition.dump();
  item.close();
  Require(item.good(), "isolated legacy cargo definition written");
  const auto gltf = ReadJson(model);
  Require(!gltf.at("extras").contains("design_version"), "cargo selects actual legacy glTF route");
  const auto mesh = CreatureGltfLoader::LoadFromFile(model.string());
  Require(mesh && mesh->primitives.size() == 3, "cargo has three genuine indexed primitives");
  report["fixture"] = {{"source", source.generic_string()}, {"assets", assets.generic_string()},
      {"atlas_rgba", {192,128,64,255}}, {"primitives", Json::array()},
      {"light_reference", "closed solid six-face shell, no emitters: independently computed sky0/block0"}};
  for (const auto &primitive : mesh->primitives)
    report["fixture"]["primitives"].push_back({{"mesh_hash", primitive.GpuHash},
                                               {"indices", primitive.mesh.indices.size()}});
  return assets;
}

class RecordingSink final : public ICreatureDrawSink
{
public:
  RecordingSink(UCreatureDrawPass &pass, UShaderProgram &shader) : Pass(pass), Shader(shader) {}
  void SetCreatureLight(const glm::vec2 &light) override { Pass.SetActiveLight(light); QueueLight = light; }
  void SetCreatureFog(float fog) override { Pass.SetActiveFog(fog); }
  void DrawBoneSkeletonMesh(const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu &mesh) override
  {
    const auto before = Pass.GetStats().CreatureDrawCalls;
    Pass.DrawBoneSkeletonMesh(mvp, texture, mesh);
    const auto location = Shader.GetUniformLocation("uCreatureLight");
    glm::vec2 bound(-1.f);
    if (location >= 0)
      glGetUniformfv(Shader.GetProgramID(), location, &bound[0]);
    Rows.push_back({{"program", Shader.GetProgramID()}, {"texture", texture},
        {"mesh_hash", mesh.GpuHash}, {"index_count", mesh.indices.size()},
        {"queue_light", Pair(QueueLight)}, {"actual_uniform", Pair(bound)},
        {"uniform_present", location >= 0},
        {"issue_delta", Pass.GetStats().CreatureDrawCalls - before}});
  }
  void DrawTexturedPart(const glm::mat4 &, GLuint, CreaturePartMesh) override { Unexpected(); }
  void DrawSkinnedMesh(const glm::mat4 &, GLuint, const GltfPrimitiveCpu &,
                       const std::shared_ptr<const std::vector<glm::mat4>> &) override { Unexpected(); }
  void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override { Unexpected(); }
  void DrawBillboard(const glm::mat4 &, GLuint, const glm::vec4 &) override { Unexpected(); }
  void DrawItemSurface(const ItemDrawRequest &) override { Unexpected(); }
  Json Rows = Json::array();
private:
  static void Unexpected() { throw std::runtime_error("unexpected non-legacy cargo queue route"); }
  UCreatureDrawPass &Pass;
  UShaderProgram &Shader;
  glm::vec2 QueueLight{0.f};
};

inline bool Token(const std::string &row, const char *name, uint64_t value)
{
  const auto expected = std::string(" ") + name + "=" + std::to_string(value);
  const auto first = row.find(expected);
  return first != row.npos && (first + expected.size() == row.size() || row[first + expected.size()] == ' ');
}

inline void Run(const fs::path &root, const fs::path &report_path, Json &report)
{
  auto &result = report["legacy_cargo_light"];
  result = {{"status", "FAIL"}, {"rows", Json::array()},
      {"scope", "Actual ordinary Grab and WorldItemSystem Draw, own physical field and normal GL binder; no native/pose/pixel/full consumer acceptance"}};
  try
  {
    Require(UJobStageTrace::VisualBlackTraceEnabled() && google::IsGoogleLoggingInitialized(),
            "cargo fixture requires existing GL-driver logging and CUBA_VISUAL_BLACK_TRACE=1");
    IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
    const auto assets = StageAssets(root, report_path, result);
    UItemDefinitionStorage items;
    items.Load((assets / "definitions").string());
    const auto *item = items.Get("raw_meat");
    Require(item && !FindItemSurfaceAsset(item->ModelPath, UItemDefinitionStorage::ContentRevision()),
            "cargo item remains actual legacy with no modern override");
    UWorld world(MakePhysicsTestTextureStorage(), nullptr);
    auto &physics = world.GetItemSystem();
    Require(physics.Count() == 0, "cargo fixture starts with no physical bodies");
    UWorldRenderReadAdapter worldRead(world);
    struct Restore
    {
      const UItemDefinitionStorage *Prior;
      ~Restore() { WornEquipmentDrawer::SetItemDefinitions(Prior); }
    } restore{WornEquipmentDrawer::ItemDefinitions()};
    WornEquipmentDrawer::SetItemDefinitions(&items);
    world.SetItemDefinitionStorage(&items);
    auto definitions = std::make_shared<UBlockDefinitionStorage>();
    BlockDefinition stone;
    stone.Name = "stone";
    stone.Physics = BlockPhysicsProfile::Solid();
    definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
    world.SetBlockDefinitionStorage(definitions);
    auto &blocks = world.GetBlockWorld();
    blocks.SetFluidDefinitions(definitions.get());
    blocks.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    // Every path from the chosen air cell to any external sky crosses an
    // opaque, non-emitting wall. The expected0/0 does not come from a binder.
    for (int y = 0; y < 16; ++y)
      for (int z = 0; z < 16; ++z)
        for (int x = 0; x < 16; ++x)
          if (x == 0 || x == 15 || y == 0 || y == 15 || z == 0 || z == 15)
            blocks.SetBlock({x, y, z}, 8);
    RelightJobSpec spec;
    spec.min_world_y = 0;
    spec.max_world_y = 15;
    spec.include_known_air_outputs = true;
    const auto calculated = UChunkRelightSnapshot::CaptureSections(blocks, spec, {{0, 0, 0}}).Compute(world.GetBlockRegistry());
    const bool installed = calculated.inputs_complete && calculated.chunks.size() == 1 &&
        InstallComputedLight(blocks, calculated.chunks.front(), true, true);
    const auto certified = installed
        ? blocks.RecordLightCalculation(calculated, world.GetBlockRegistry().GetDefinitionsCatalogSnapshot()) : 0;
    const glm::ivec3 cell(4, 4, 4), coord(0);
    const auto independent = blocks.SampleSceneLight(cell);
    result["own_field_before_draw"] = {{"cell", Cell(cell)}, {"policy", "Physical"},
        {"state", static_cast<int>(independent.state)}, {"ready", independent.IsReady()},
        {"packed", independent.packed ? Json(*independent.packed) : Json(nullptr)},
        {"incarnation", independent.field_incarnation}, {"revision", independent.field_revision},
        {"expected_sky_block", {0, 0}}, {"inputs_complete", calculated.inputs_complete},
        {"computed_sections", calculated.chunks.size()}, {"installed", installed}, {"certified_sections", certified}};
    Require(installed && certified == 1,
            "cargo closed room computes a real certified field");
    auto creatures = std::make_shared<UCreatureDefinitionStorage>();
    Require(creatures->LoadFile((root / "models/creatures/human/creature.json").string()),
            "registered carrier uses the actual human definition");
    world.SetCreatureDefinitionStorage(creatures);
    const auto carrierId = world.SpawnCreature("human", {4, 2, 2}, "", CreatureSpawnSource::Qa);
    auto *actor = world.GetCreature(carrierId);
    Require(actor != nullptr, "ordinary carrier is registered in the world");
    actor->SetBodyOrigin({4, 2, 2});
    world.SyncPhysicalCreatureIndex();
    const auto eye = actor->GetEyePosition();
    const auto position = eye + glm::vec3(0, 0, 2);
    Require(glm::ivec3(glm::floor(position + glm::vec3(.5f))) == cell &&
                !world.GetBlockRegistry().BlocksMovement(blocks.GetBlock(cell)),
            "authored cargo physical centre rounds to the declared air cell");
    world.SetSpawnPoint(position);
    result["own_field_before_draw"]["carrier"] = carrierId;
    result["own_field_before_draw"]["carrier_eye"] = Vec(eye);
    result["own_field_before_draw"]["body_position"] = Vec(position);
    Require(world.GetLightingPipeline().GetMode() != LightingMode::Flat &&
                independent.state == SceneLightState::Computed && independent.IsReady() &&
                *independent.packed == PackLight(0, 0) && independent.field_incarnation > 0 && independent.field_revision > 0,
            "independent own cell has actual current computed0/0 before any provider request");
    const auto frame = world.GetStreamingFrameEpoch();
    const auto epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    const auto &demand = world.GetRenderDemandStore();
    const auto hasDemand = [&] { return demand.HasLightSampleDemand(coord, epoch, frame); };
    Require(!hasDemand(), "new cargo world has no prior item demand lease");
    UShaderManager shaders;
    UCreatureDrawPass pass;
    struct ReleasePass
    {
      UCreatureDrawPass &Pass;
      ~ReleasePass() { Pass.DestroyBuffers(); CreatureMeshGpuCache::Instance().DestroyAll(); }
    } release{pass};
    Require(pass.InitBuffers(shaders), "cargo uses the normal production creature pass");
    const auto shader = shaders.GetShader("creature");
    Require(shader && shader->IsValid(), "actual normal fragment program linked");
    UItemQaTarget target(256, 256);
    target.Bind();
    glActiveTexture(GL_TEXTURE0);
    shader->Use();
    shader->SetFloat("uCreatureLitEnabled", 1.f);
    shader->Unuse();
    SceneProviderTrace trace;
    bool controls = true;
    const auto vp = glm::translate(glm::mat4(1.f), -position);
    const auto drawControl = [&](const char *name, const glm::mat4 &matrix, glm::vec3 camera,
                                 float distance, size_t expectedRequests)
    {
      CreatureDrawQueue queue;
      const auto before = trace.Events.size();
      UWorldItemDrawPass::Draw(worldRead, queue, matrix, true, camera, distance, true);
      const bool passed = queue.Size() == expectedRequests && trace.Events.size() == before && !hasDemand();
      result["rows"].push_back({{"name", name}, {"queue_requests", queue.Size()},
          {"provider_requests", trace.Events.size() - before}, {"demand", hasDemand()}, {"passed", passed}});
      controls &= passed;
    };
    drawControl("empty_zero_admission", vp, position, 40.f, 0);
    const auto grab = [&](const std::string &id)
    {
      InventoryEntryRef stack{InventoryEntryKind::Item, id, 1, false};
      const auto bodyId = physics.SpawnStack(position - glm::vec3(0, .2f, 0), stack);
      std::string reason;
      Require(bodyId > 0 && physics.Grab(world, *actor, eye, {0, 0, 1}, reason),
              ("public ordinary cargo Grab failed: " + reason).c_str());
      const auto &bodies = physics.GetActiveItems();
      Require(bodies.size() == 1 && bodies.front().id == bodyId && bodies.front().carrierId == carrierId &&
                  bodies.front().stack.instanceId != 0 && glm::distance(bodies.front().position, position) < .00001f,
              "Grab retained the exact physical body and registered carrier");
      return bodyId;
    };
    grab("fixture_missing_cargo_model");
    drawControl("missing_model_keeps_nonlegacy_cube_without_demand", vp, position, 40.f, 1);
    physics.Clear();
    actor->CarryHandCount = 0;
    const auto bodyId = grab("raw_meat");
    const auto instance = physics.GetActiveItems().front().stack.instanceId;
    drawControl("distance_culled", vp, position + glm::vec3(100, 0, 0), 1.f, 0);
    drawControl("clip_culled", glm::translate(glm::mat4(1.f), glm::vec3(10, 0, 0)) * vp,
                position, 40.f, 0);
    auto &row = result["admitted"];
    row = {{"body_id", bodyId}, {"item_instance", instance}, {"carrier_id", carrierId},
        {"ordinary_grab", true}, {"position", Vec(position)}, {"expected_cell", Cell(cell)},
        {"world_epoch", epoch}, {"frame_epoch", frame}, {"expected_light", {0.f, 0.f}}, {"queue", Json::array()}};
    CreatureDrawQueue queue;
    UWorldItemDrawPass::Draw(worldRead, queue, vp, true, position, 40.f, true);
    for (const auto &request : queue.InspectRequests())
      row["queue"].push_back({{"kind", static_cast<int>(request.Kind)}, {"light", Pair(request.Light)},
          {"mesh_hash", request.SkeletalMesh ? request.SkeletalMesh->GpuHash : 0},
          {"index_count", request.SkeletalMesh ? request.SkeletalMesh->indices.size() : 0}});
    row["provider_requests"] = trace.Count(instance);
    row["provider_trace"] = trace.Events;
    row["demand"] = hasDemand();
    RecordingSink sink(pass, *shader);
    queue.Flush(sink);
    row["issued"] = sink.Rows;
    bool stamped = queue.Size() == 3 && sink.Rows.size() == 3;
    for (const auto &request : queue.InspectRequests())
      stamped &= request.Kind == CreatureDrawKind::SkeletalMesh && request.Light == glm::vec2(0.f);
    for (const auto &issue : sink.Rows)
      stamped &= issue.at("uniform_present").get<bool>() && issue.at("issue_delta") == 1 &&
                 issue.at("actual_uniform") == Pair(glm::vec2(0.f));
    const bool source = trace.Count(instance) == 1 && trace.Events.size() == 1 && hasDemand() &&
        trace.Events.front().find(" cell=(4,4,4) ") != std::string::npos &&
        Token(trace.Events.front(), "physical", 1) && Token(trace.Events.front(), "state", 2) &&
        Token(trace.Events.front(), "ready", 1) && Token(trace.Events.front(), "sky", 0) &&
        Token(trace.Events.front(), "block_light", 0) &&
        Token(trace.Events.front(), "field_incarnation", independent.field_incarnation) &&
        Token(trace.Events.front(), "field_revision", independent.field_revision);
    row["source_match"] = source;
    row["queue_and_actual_binder_match"] = stamped;
    result["controls_passed"] = controls;
    result["gl_error"] = glGetError();
    // In the original core this records all three1/0 queue+uniform values,
    // zero provider events/demand, and only now fails against certified0/0.
    Require(controls && source && stamped && result["gl_error"] == GL_NO_ERROR,
            "legacy physical cargo must query its admitted own field once and bind its exact0/0 pair");
    result["status"] = "PASS";
  }
  catch (const std::exception &error)
  {
    result["failure"] = error.what();
    throw;
  }
}
} // namespace cutum::legacy_cargo_light_fixture
