#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Items/FpViewmodelRenderer.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Engine/CarrierBodyCapture.h"
#include "Test/Native/ItemPresentationQa.h"
#include "Test/PhysicsTestWorldFixture.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "Render/Engine/WorldItemDrawPass.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glog/logging.h>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>
#include <string_view>

namespace cutum
{
namespace legacy_loose_queue_fixture
{
inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

class SceneProviderTrace final : public google::LogSink
{
public:
  SceneProviderTrace() { google::AddLogSink(this); }
  ~SceneProviderTrace() override { google::RemoveLogSink(this); }

  void send(google::LogSeverity, const char *, const char *, int,
            const google::LogMessageTime &, const char *text, size_t length) override
  {
    const std::string_view row(text, length);
    if (row.find("[SceneLightSample] ") != row.npos &&
        row.find(" consumer=item ") != row.npos)
      Events.emplace_back(row);
  }

  size_t Count(uint64_t instance) const
  {
    const auto identity = " consumer_identity=" + std::to_string(instance) + " ";
    return std::count_if(Events.begin(), Events.end(), [&](const std::string &row)
                         { return row.find(identity) != row.npos; });
  }

  std::vector<std::string> Events;
};

class WorldDrawSink final : public ICreatureDrawSink
{
public:
  WorldDrawSink(UCreatureDrawPass &pass, UShaderProgram &shader)
      : Pass(pass), Shader(shader)
  {
  }

  void DrawTexturedPart(const glm::mat4 &, GLuint, CreaturePartMesh) override
  {
    throw std::runtime_error("unexpected textured-part queue entry");
  }
  void DrawBoneSkeletonMesh(const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu &mesh) override
  {
    const auto before = Pass.GetStats().CreatureDrawCalls;
    Pass.DrawBoneSkeletonMesh(mvp, texture, mesh);
    Require(Pass.GetStats().CreatureDrawCalls == before + 1,
            "production creature binder issued one skeletal draw");
    const auto location = Shader.GetUniformLocation("uCreatureLight");
    Require(location >= 0, "actual legacy world shader has the light uniform");
    glm::vec2 bound(-1.f);
    glGetUniformfv(Shader.GetProgramID(), location, &bound[0]);
    Require(bound == Expected, "issued draw retained its queue light pair");
    BoundPairs.push_back(bound);
  }
  void DrawSkinnedMesh(const glm::mat4 &, GLuint, const GltfPrimitiveCpu &,
                       const std::shared_ptr<const std::vector<glm::mat4>> &) override
  {
    throw std::runtime_error("unexpected skinned queue entry");
  }
  void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override
  {
    throw std::runtime_error("unexpected wireframe queue entry");
  }
  void DrawBillboard(const glm::mat4 &, GLuint, const glm::vec4 &) override
  {
    throw std::runtime_error("unexpected billboard queue entry");
  }
  void DrawItemSurface(const ItemDrawRequest &) override
  {
    throw std::runtime_error("unexpected modern item-surface queue entry");
  }
  void SetCreatureLight(const glm::vec2 &value) override
  {
    Expected = value;
    Pass.SetActiveLight(value);
  }
  void SetCreatureFog(float value) override { Pass.SetActiveFog(value); }

  UCreatureDrawPass &Pass;
  UShaderProgram &Shader;
  glm::vec2 Expected{0.f};
  std::vector<glm::vec2> BoundPairs;
};

inline SceneLightSample CertifiedCarrierSample(const UBlockRegistry &registry,
                                                UBlockDefinitionStorage &definitions)
{
  UBlockWorld world;
  world.SetFluidDefinitions(&definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  RelightJobSpec spec;
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.include_known_air_outputs = true;
  const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {{0, -3, 0}})
                          .Compute(registry);
  Require(result.inputs_complete && result.chunks.size() == 1 &&
              InstallComputedLight(world, result.chunks.front(), true, true) &&
              world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
          "standalone authored open sky computes and certifies a carrier sample");
  return world.SampleSceneLight({4, -40, 4});
}

inline void WriteArmorDefinition(const std::filesystem::path &folder,
                                 const std::string &modelPath)
{
  Require(std::filesystem::create_directory(folder),
          "queue controls own a unique test-only definition folder");
  std::ofstream file(folder / "legacy_queue_head.json");
  file << nlohmann::json{{"id", "legacy_queue_head"}, {"model", modelPath},
                         {"types", {"armor", "head"}}, {"stack_max", 1},
                         {"armor", {{"slots", {"head"}}}}}.dump();
  file.close();
  Require(file.good(), "isolated armor definition selects the same legacy geometry");
}
} // namespace legacy_loose_queue_fixture

/// Call in the existing legacy FP driver's GL context after its icon witness.
/// assets contains the driver's genuine legacy model, atlas, and definitions.
inline nlohmann::json LegacyOwnerSample(const CreatureDrawQueue *queue = nullptr)
{
  VisualAssetCensus census;
  UFpViewmodelRenderer::InspectLegacyVisualAssets(census);
  WornEquipmentDrawer::InspectVisualAssets(census);
  if (queue)
    census.AddQueue(*queue);
  const auto storage = census.Result();
  const auto &mesh = storage.rows[static_cast<size_t>(VisualAssetKind::Gltf)];
  const auto refs = [&](VisualAssetOwner owner) {
    return mesh.references[static_cast<size_t>(owner)];
  };
  return {{"supported", storage.supported}, {"unknown", storage.unmeasuredReferences},
          {"nonowning", storage.nonowningMeshes}, {"tables", storage.legacyTableBytes},
          {"metadata", storage.equipmentEntries}, {"metadata_bytes", storage.equipmentTableBytes},
          {"queue_bytes", storage.queueBytes}, {"assets", mesh.detached},
          {"controls", mesh.detachedControlBytes}, {"payload", mesh.detachedPayloadBytes},
          {"fp", refs(VisualAssetOwner::Viewmodel)}, {"equipment", refs(VisualAssetOwner::Equipment)},
          {"queued", refs(VisualAssetOwner::Queue)}};
}

inline void RunLegacyLooseQueueControls(nlohmann::json &report,
                                        const std::filesystem::path &assets)
{
  using namespace legacy_loose_queue_fixture;
  auto &result = report["legacy_loose_queue_controls"];
  result = {{"status", "FAIL"},
            {"scope", "actual provider/queue/world binder, controlled carrier stamp; native carrier selection and pose stay open"}};
  Require(UJobStageTrace::VisualBlackTraceEnabled(),
          "legacy loose queue controls require CUBA_VISUAL_BLACK_TRACE=1");
  Require(google::IsGoogleLoggingInitialized(),
          "initialize the driver's existing logging before the queue controls");

  UItemDefinitionStorage items;
  items.Load((assets / "definitions").string());
  const auto *raw = items.Get("raw_meat");
  Require(raw != nullptr, "legacy loose queue controls use the staged item definition");
  const auto armor = assets / "queue-control-definitions";
  WriteArmorDefinition(armor, raw->ModelPath);
  items.LoadOverlay(armor.string());
  struct RestoreFixture
  {
    const UItemDefinitionStorage *PriorItems;
    ~RestoreFixture()
    {
      WornEquipmentDrawer::SetItemDefinitions(PriorItems);
    }
  } restore{WornEquipmentDrawer::ItemDefinitions()};
  WornEquipmentDrawer::SetItemDefinitions(&items);

  UWorld world(MakePhysicsTestTextureStorage(), nullptr);
  auto &physics = world.GetItemSystem();
  Require(physics.Count() == 0, "standalone queue fixture starts with no physical bodies");
  UWorldRenderReadAdapter worldRead(world);
  world.SetItemDefinitionStorage(&items);
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Physics = BlockPhysicsProfile::Solid();
  definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
  world.SetBlockDefinitionStorage(definitions);
  world.GetBlockWorld().SetFluidDefinitions(definitions.get());
  const glm::vec3 visiblePosition(4, 4, 4), culledPosition(20, 4, 4);
  const glm::ivec3 visibleCoord(0), culledCoord(1, 0, 0);
  world.SetSpawnPoint(visiblePosition);
  const auto pendingField =
      world.GetBlockWorld().GetChunkManager().EnsureSectionLightField(visibleCoord);
  const auto pending = world.GetBlockWorld().SampleSceneLight({4, 4, 4});
  Require(pendingField && pending.state == SceneLightState::Transient &&
              !pending.IsReady() && !pending.packed &&
              pending.field_incarnation == pendingField->GetIncarnation(),
          "visible item has a real field owner without a certified receipt");

  const InventoryEntryRef held{InventoryEntryKind::Item, "raw_meat", 1, false};
  const auto visibleId = physics.SpawnStack(visiblePosition, held);
  const auto culledId = physics.SpawnStack(culledPosition, held);
  const auto &bodies = physics.GetActiveItems();
  Require(visibleId > 0 && culledId > 0 && bodies.size() == 2 &&
              bodies[0].id == visibleId && bodies[1].id == culledId &&
              bodies[0].stack.instanceId != 0 && bodies[1].stack.instanceId != 0,
          "two physical loose bodies have distinct recorded identities");
  const auto visibleInstance = bodies[0].stack.instanceId;
  const auto culledInstance = bodies[1].stack.instanceId;
  Require(visibleInstance != culledInstance, "provider can distinguish both item identities");
  result["body_instances"] = {visibleInstance, culledInstance};

  const auto carrier = CertifiedCarrierSample(world.GetBlockRegistry(), *definitions);
  Require(carrier.state == SceneLightState::Computed && carrier.packed &&
              *carrier.packed == PackLight(15, 0),
          "carrier control uses an independently certified non-ambient pair");
  const glm::vec2 carrierPair(1.f, 0.f);
  UCreature actor(1, "human", visiblePosition, {0, 1.62f, 0});
  auto &inventory = actor.GetInventory();
  inventory.SetItemDefinitions(&items);
  inventory.SetCreative(true);
  inventory.EnsureHotbarCount(1);
  Require(inventory.AssignToHotbar(0, 0, held), "fixture equips the actual held item");
  inventory.SetActiveSlot(0, 0);
  const InventoryEntryRef helmet{InventoryEntryKind::Item, "legacy_queue_head", 1, false};
  Require(inventory.EquipArmor(0, helmet, items, false),
          "fixture equips the actual legacy armor overlay");
  const auto eye = bodies[0].position;
  const auto vp = glm::translate(glm::mat4(1.f), -eye);
  const auto actorModel = glm::translate(glm::mat4(1.f), eye);
  const auto bones = [](const std::string &name, glm::mat4 &matrix)
  {
    if (name != "head" && name != "rightItem")
      return false;
    matrix = glm::translate(glm::mat4(1.f), {name == "head" ? -.45f : .45f, 0.f, 0.f});
    return true;
  };
  CreatureDrawQueue queue;
  WornEquipmentDrawer::SubmitWieldedFromCreature(queue, actor, &items, vp, actorModel, bones);
  const auto heldCount = queue.Size();
  WornEquipmentDrawer::SubmitFromCreature(queue, actor, vp, actorModel, bones);
  const auto equipmentCount = queue.Size();
  report["legacy_owners"]["equipment"] = LegacyOwnerSample();
  report["legacy_owners"]["queued"] = LegacyOwnerSample(&queue);
  const auto &cold = report.at("legacy_owners").at("cold");
  const auto &warm = report.at("legacy_owners").at("equipment");
  Require(cold.at("metadata_bytes") == 0 && warm.at("metadata_bytes") > 0 &&
          warm.at("supported") == true && warm.at("unknown") == 0,
          "cold inspection is allocation free and active equipment is accounted");
  for (const auto &count : warm.at("metadata"))
    Require(count > 0, "worn and held paths and transforms each have live entries");
  {
    CreatureDrawQueue repeat;
    WornEquipmentDrawer::SubmitWieldedFromCreature(repeat, actor, &items, vp, actorModel, bones);
    WornEquipmentDrawer::SubmitFromCreature(repeat, actor, vp, actorModel, bones);
    const auto sample = LegacyOwnerSample(&repeat);
    Require(repeat.Size() == 6 && sample.at("metadata") == warm.at("metadata") &&
            sample.at("metadata_bytes") == warm.at("metadata_bytes"), "stable equipment metadata");
    report["legacy_owners"]["repeat"] = sample;
  }
  Require(heldCount == 3 && equipmentCount == 6,
          "actual wield and worn fallbacks submit three genuine primitives each");
  {
    LegacyHeldCarrierOcclusionAudit actual;
    CaptureCarrierBodyKeys(actual, queue.InspectRequests(), heldCount, equipmentCount);
    Require(!actual.Refusal && actual.Body.size() == 3 &&
            actual.Body.front().Mesh == queue.InspectRequests()[heldCount].SkeletalMesh.get(),
            "capture the actual equipment subrange without copying its geometry");
    std::vector<CreatureDrawRequest> requests(65);
    const auto refuse = [&](size_t first, size_t last) {
      LegacyHeldCarrierOcclusionAudit audit;
      CaptureCarrierBodyKeys(audit, requests, first, last);
      Require(audit.Refusal && !audit.Body.capacity(), "invalid prefix leaves no partial body");
    };
    refuse(0, 0);
    refuse(2, 1);
    refuse(64, 66);
    refuse(0, 65);
    LegacyHeldCarrierOcclusionAudit full;
    CaptureCarrierBodyKeys(full, requests, 1, 65);
    Require(!full.Refusal && full.Body.size() == 64 && full.Body.capacity() == 64 &&
            full.Body.front().QueueIndex == 1 && full.Body.back().QueueIndex == 64,
            "accept exactly 64 body submissions");
    const auto *backing = full.Body.data();
    CaptureCarrierBodyKeys(full, requests, 0, 1);
    Require(full.Refusal && full.Body.size() == 64 && full.Body.data() == backing,
            "a repeated capture cannot grow or replace the prefix");
    requests[1].Kind = CreatureDrawKind::SkinnedMesh;
    refuse(0, 2);
    auto mesh = std::make_shared<BoneSkeletonCubeMeshCpu>();
    requests[1].Kind = CreatureDrawKind::SkeletalMesh;
    requests[1].SkeletalMesh = mesh;
    mesh->interleavedPosUv.resize(8192 * 5, 1.f);
    mesh->indices.resize(12288);
    LegacyHeldCarrierOcclusionAudit limit;
    CaptureCarrierBodyKeys(limit, requests, 1, 2);
    Require(!limit.Refusal && limit.Body.size() == 1 &&
            limit.Body.front().MeshHash == SkeletalMeshGpuHash(*mesh),
            "accept complete geometry at both limits");
    mesh->indices.resize(12291);
    refuse(1, 2);
    mesh->indices.resize(12288);
    mesh->interleavedPosUv.resize(8193 * 5);
    refuse(1, 2);
    mesh->interleavedPosUv.pop_back();
    refuse(1, 2);
    report["carrier_prefix"] = {{"draws", full.Body.size()}, {"repeated_refused", bool(full.Refusal)},
        {"record_bytes", sizeof(LegacyHeldCarrierBodyIssue)}, {"real_subrange", actual.Body.size()},
        {"vertices", limit.Body.front().VertexCount}, {"indices", limit.Body.front().IndexCount}};
  }
  queue.StampLight(0, carrierPair);

  UShaderManager shaders;
  UCreatureDrawPass pass;
  struct ReleasePass
  {
    UCreatureDrawPass &Pass;
    ~ReleasePass()
    {
      Pass.DestroyBuffers();
      CreatureMeshGpuCache::Instance().DestroyAll();
    }
  } release{pass};
  Require(pass.InitBuffers(shaders), "existing world creature pass initializes in the standalone GL context");
  const auto shader = shaders.GetShader("creature");
  Require(shader && shader->IsValid(), "retained world creature shader is linked");
  UItemQaTarget target(256, 256);
  target.Bind();
  glActiveTexture(GL_TEXTURE0);
  shader->Use();
  shader->SetFloat("uCreatureLitEnabled", 1.f);
  shader->Unuse();

  SceneProviderTrace trace;
  LegacyLooseItemDrawAudit audit;
  audit.BodyId = visibleId;
  UItemSurfaceDrawAuditScope observation(nullptr, &audit);
  const auto worldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  const auto frameEpoch = world.GetStreamingFrameEpoch();
  const auto &demand = world.GetRenderDemandStore();
  Require(!demand.HasLightSampleDemand(visibleCoord, worldEpoch, frameEpoch) &&
              !demand.HasLightSampleDemand(culledCoord, worldEpoch, frameEpoch),
          "both demand slots start without a presentation lease");
  UWorldItemDrawPass::Draw(worldRead, queue, vp, true, eye, 40.f, true);
  const auto visibleEvents = trace.Count(visibleInstance);
  const auto culledEvents = trace.Count(culledInstance);
  const bool visibleDemand = demand.HasLightSampleDemand(visibleCoord, worldEpoch, frameEpoch);
  const bool culledDemand = demand.HasLightSampleDemand(culledCoord, worldEpoch, frameEpoch);
  result["provider"] = {{"visible_events", visibleEvents}, {"culled_events", culledEvents},
                        {"visible_demand", visibleDemand}, {"culled_demand", culledDemand},
                        {"trace", trace.Events}};
  Require(trace.Events.size() == 1 && visibleEvents == 1 && culledEvents == 0 &&
              visibleDemand && !culledDemand,
          "provider observes one admitted item request and no request or lease from the culled item");
  Require(queue.Size() == equipmentCount + 3 && audit.Primitives.size() == 3 &&
              audit.SampleRequests == 1 && audit.ItemInstance == visibleInstance &&
              audit.Sample.state == SceneLightState::Transient && !audit.Sample.IsReady() &&
              !audit.Sample.packed && audit.Sample.field_incarnation == pending.field_incarnation &&
              audit.Sample.field_revision == pending.field_revision,
          "pending body keeps its real field identity and remains queued with no fake certificate");
  for (size_t index = 0; index < queue.Size(); ++index)
  {
    const auto &request = queue.InspectRequests()[index];
    Require(request.Kind == CreatureDrawKind::SkeletalMesh &&
                request.Light == (index < equipmentCount ? carrierPair : glm::vec2(0.f)),
            "appended pending range leaves the held and worn carrier stamp intact");
  }

  WorldDrawSink sink(pass, *shader);
  queue.Flush(sink);
  const auto carrierDraws = std::count(sink.BoundPairs.begin(), sink.BoundPairs.end(), carrierPair);
  const auto ambientDraws = std::count(sink.BoundPairs.begin(), sink.BoundPairs.end(), glm::vec2(0.f));
  const auto pendingDraws = std::count_if(audit.Primitives.begin(), audit.Primitives.end(),
      [](const auto &primitive)
      {
        return primitive.Issues == 1 && primitive.IndexCount == 36 &&
               primitive.UniformsPresent && primitive.Light == glm::vec2(0.f);
      });
  result["draws"] = {{"held_requests", heldCount}, {"worn_requests", equipmentCount - heldCount},
                     {"carrier_issues", carrierDraws}, {"ambient_issues", ambientDraws},
                     {"pending_issues", pendingDraws}, {"culled_issues", 0},
                     {"pending_ready", audit.Sample.IsReady()},
                     {"pending_state", static_cast<int>(audit.Sample.state)},
                     {"pending_incarnation", audit.Sample.field_incarnation},
                     {"pending_revision", audit.Sample.field_revision},
                     {"carrier_packed", *carrier.packed}};
  Require(sink.BoundPairs.size() == 9 && carrierDraws == 6 && ambientDraws == 3 &&
              pendingDraws == 3 && glGetError() == GL_NO_ERROR,
          "world shader issues the three pending ambient draws and six unchanged equipment draws");
  CreatureDrawQueue cubes;
  const auto inspectCube = [&](const char *phase, size_t owners, size_t queued)
  {
    VisualAssetCensus census;
    WornEquipmentDrawer::InspectVisualAssets(census);
    census.AddQueue(cubes);
    const auto storage = census.Result();
    const auto &row = storage.rows[static_cast<size_t>(VisualAssetKind::LegacyParts)];
    Require(storage.supported && !storage.nonowningMeshes && !storage.unmeasuredReferences &&
                row.detached == owners &&
                row.references[static_cast<size_t>(VisualAssetOwner::Equipment)] == owners &&
                row.references[static_cast<size_t>(VisualAssetOwner::Queue)] == queued,
            "fallback cube has one measured owner and the expected queue aliases");
    const auto expected = owners * (sizeof(BoneSkeletonCubeMeshCpu) +
                                    120 * sizeof(float) + 36 * sizeof(unsigned));
    Require(row.detachedPayloadBytes == expected && (row.detachedControlBytes > 0) == (owners > 0),
            "fallback cube storage counted once across aliases");
    report["cube"][phase] = {{"owners", row.detached}, {"queued", queued},
                            {"payload", row.detachedPayloadBytes}, {"control", row.detachedControlBytes}};
  };
  inspectCube("cold", 0, 0);
  Require(!WornEquipmentDrawer::SubmitLoose(cubes, "fixture_missing_loose", vp, actorModel, glm::vec3(1)) &&
          !WornEquipmentDrawer::SubmitCarried(cubes, "fixture_missing_carried", vp, actorModel,
                                              glm::vec3(.5f), glm::vec3(1, 0, 0), 0) &&
          cubes.Size() == 2, "missing loose and carried items submit fallback cubes");
  {
    const auto &mesh = cubes.InspectRequests()[0].SkeletalMesh;
    const auto &other = cubes.InspectRequests()[1].SkeletalMesh;
    Require(mesh && mesh == other && !mesh.owner_before(other) && !other.owner_before(mesh) &&
            mesh.use_count() == 3 && mesh->interleavedPosUv.size() == 120 && mesh->indices.size() == 36,
            "both cube draws borrow the same indexed geometry from a live owner");
    constexpr int slots[] = {2, 0, 5, 4, 3, 1};
    for (size_t i = 0; i < 24; ++i)
      Require(mesh->interleavedPosUv[i*5+3] == (slots[i/4] + float(i%4 == 1 || i%4 == 2))/6.f &&
              mesh->interleavedPosUv[i*5+4] == float(i%4 < 2), "cube atlas coordinates");
  }
  inspectCube("queued", 1, 2);
  cubes.Clear();
  inspectCube("cleared", 1, 0);
  result["status"] = "PASS";
}
} // namespace cutum
