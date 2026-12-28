#pragma once

#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureVisualRigid.h"
#include "Creatures/Visual/CreatureVisualSprite.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Diagnostics/MemoryAccounting/ActorStorageCensus.h"
#include "Diagnostics/MemoryAccounting/GltfPaletteStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Pose/CreaturePoseParams.h"
#include "Core/Settings/RenderSettings.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Render/Engine/DynamicMeshStorage.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/FpViewmodelRenderer.h"
#include "Items/ItemDrawRequest.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "Test/PreviewGpuStorageFixture.h"

namespace cutum::actor_gpu_storage_fixture
{
using gui_context_fixture::Require;
using Role = TerrainGpuBufferRole;

struct RefuseSkinMap
{
  PFNGLMAPBUFFERRANGEPROC original = __glewMapBufferRange;
  static inline GLint vertex{}, index{}, vertexBytes{}, indexBytes{};
  RefuseSkinMap()
  {
    vertex = index = vertexBytes = indexBytes = 0;
    __glewMapBufferRange = Observe;
  }
  ~RefuseSkinMap() { __glewMapBufferRange = original; }
  static void *GLAPIENTRY Observe(GLenum, GLintptr, GLsizeiptr, GLbitfield)
  {
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vertex);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &index);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &vertexBytes);
    glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &indexBytes);
    return nullptr;
  }
};

struct ObserveMeshGeneration
{
  static inline PFNGLGENVERTEXARRAYSPROC original{};
  static inline GLuint prior{};
  static inline bool retired{};
  explicit ObserveMeshGeneration(GLuint vao)
  {
    prior = vao;
    retired = false;
    original = __glewGenVertexArrays;
    __glewGenVertexArrays = Observe;
  }
  ~ObserveMeshGeneration() { __glewGenVertexArrays = original; }
  static void GLAPIENTRY Observe(GLsizei n, GLuint *names)
  {
    retired = !glIsVertexArray(prior) && !glIsBuffer(vertex) && !glIsBuffer(index);
    original(n, names);
  }
  static inline GLint vertex{}, index{};
};

inline nlohmann::json CheckMeshLifetime(CreatureMeshGpuCache &cache)
{
  const auto inspect = [&] {
    TerrainGpuBufferCensus out;
    cache.InspectGpuBuffers(out);
    return out;
  };
  GltfPrimitiveCpu skin{};
  skin.mesh.interleavedPosUv = {0,0,0,0,0, 1,0,0,1,0, 0,1,0,0,1};
  skin.mesh.indices = {0,1,2};
  const auto first = cache.GetOrCreateSkeletalMeshVao(skin.mesh);
  const auto prior = inspect();
  Require(first && prior.Read().total.bytes == 72, "resident skeletal triangle");
  size_t count = 99;
  {
    RefuseSkinMap refuse;
    Require(!cache.GetOrCreateGltfSkinnedMeshVao(skin, count) && !count,
            "refused skin mapping cannot publish a draw");
  }
  Require(RefuseSkinMap::vertexBytes == 120 && RefuseSkinMap::indexBytes == 12 &&
              !glIsBuffer(RefuseSkinMap::vertex) && !glIsBuffer(RefuseSkinMap::index) &&
              prior.Read().total.bytes == 72 && !cache.InspectOwnedStorage().skinned &&
              cache.GetOrCreateSkeletalMeshVao(skin.mesh) == first,
          "failed candidate retired while resident VAO survives");
  const auto retry = cache.GetOrCreateGltfSkinnedMeshVao(skin, count);
  Require(retry && count == 3 && retry != first &&
              cache.GetOrCreateGltfSkinnedMeshVao(skin, count) == retry && count == 3 &&
              inspect().Read().total.bytes == 204, "separate mesh tables reuse matching keys");
  skin.jointWeights = {1.f,0.f,0.f,0.f};
  const auto next = cache.GetOrCreateGltfSkinnedMeshVao(skin, count);
  const auto held = inspect();
  const auto live = held.Read();
  const auto owned = cache.InspectOwnedStorage();
  Require(next && next != retry && glIsVertexArray(retry) && owned.supported &&
              owned.skeletal == 1 && owned.skinned == 2 && !live.failedQueries &&
              live.total.objects == 6 && live.total.bytes == 336 &&
              owned.vertexBytes + owned.indexBytes == live.total.bytes,
          "changed weights retain both skinned entries until reset");
  cache.DestroyAll();
  Require(held.Read().namesWithoutObject == 6 && !glIsVertexArray(first) &&
              !glIsVertexArray(retry) && !glIsVertexArray(next) && !inspect().Read().references,
          "generation teardown retires both tables");
  Require(cache.GetOrCreateGltfSkinnedMeshVao(skin, count) && count == 3 &&
              inspect().Read().total.bytes == 132, "fresh generation loads one mesh");
  const auto pinnedSkin = cache.GetOrCreateGltfSkinnedMeshVao(skin, count);
  auto cube = skin.mesh;
  auto vao = cache.GetOrCreateSkeletalMeshVao(cube);
  CreatureDrawQueue queue;
  CreatureDrawRequest request;
  request.Kind = CreatureDrawKind::SkeletalMesh;
  request.SkeletalMesh = std::make_shared<BoneSkeletonCubeMeshCpu>(cube);
  queue.Push(request);
  queue.Push(request);
  auto pending = cube;
  pending.interleavedPosUv[0] = 9.f;
  request.SkeletalMesh = std::make_shared<BoneSkeletonCubeMeshCpu>(pending);
  queue.Push(request);
  const auto queued = DynamicMeshStorage::Actors(queue);
  nlohmann::json changed;
  for (int generation = 1; generation <= 3; ++generation)
  {
    for (int frame = 0; frame < 60; ++frame)
    {
      cube.restLocalMatrix[3][0] = float(frame);
      Require(vao && cache.GetOrCreateSkeletalMeshVao(cube) == vao,
              "changing the model transform reuses the same mesh");
    }
    GLint saved = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &saved);
    glBindVertexArray(vao);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &ObserveMeshGeneration::vertex);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ObserveMeshGeneration::index);
    glBindVertexArray(GLuint(saved));
    Require(glIsBuffer(ObserveMeshGeneration::vertex) && glIsBuffer(ObserveMeshGeneration::index),
            "previous generation has both GL stores");
    UItemDefinitionStorage::NotifyVisualAssetsChanged();
    if (generation == 1)
      changed = DynamicMeshStorage::Actors(queue);
    cube.interleavedPosUv[0] = float(generation);
    {
      ObserveMeshGeneration observer(vao);
      vao = cache.GetOrCreateSkeletalMeshVao(cube);
      Require(vao && observer.retired, "previous stores retired before replacement allocation");
    }
    const auto current = cache.InspectOwnedStorage();
    Require(current.skeletal == 1 && current.skinned == 1 && inspect().Read().total.bytes == 204 &&
                cache.GetOrCreateGltfSkinnedMeshVao(skin, count) == pinnedSkin,
            "item reload leaves independent skinned meshes intact");
  }
  const auto afterReload = DynamicMeshStorage::Actors(queue);
  for (const auto &draw : queue.InspectRequests())
    Require(cache.GetOrCreateSkeletalMeshVao(*draw.SkeletalMesh), "queued CPU mesh remains usable");
  const auto flushedBytes = inspect().Read().total.bytes;
  Require(flushedBytes == 348 && cache.InspectOwnedStorage().skeletal == 3,
          "two queued keys charge two new stores despite three requests");
  cache.DestroyAll();
  Require(!inspect().Read().references && glGetError() == GL_NO_ERROR, "clean actor cache");
  return {{"candidate_bytes", RefuseSkinMap::vertexBytes + RefuseSkinMap::indexBytes},
          {"resident_bytes", live.total.bytes}, {"retired_buffers", live.total.objects},
          {"item_reloads", 3}, {"transform_hits", 180}, {"queued", queued},
          {"revision_changed", changed}, {"after_reload", afterReload}, {"flushed_bytes", flushedBytes}};
}

inline nlohmann::json CheckPaletteReload(const CreatureDrawContext &context)
{
  CreatureDrawQueue queue;
  auto ctx = context;
  ctx.Queue = &queue;
  auto &cache = CreatureGltfCache::Instance();
  cache.Clear();
  CreatureDefinition def{};
  def.Id = "rat";
  def.visual.sourceDirectory =
      (IUPlatformPaths::Current().AssetRoot() / "models/creatures/rat").generic_string();
  UCreature actor(2, def.Id, glm::vec3(0.f), glm::vec3(0.f));
  UCreatureVisualGltf visual;
  const auto update = [&] {
    visual.UpdatePose(actor, CreatureLocomotionFacts{}, CreaturePoseParams{}, def, .04f);
  };
  const auto submit = [&] {
    const auto first = queue.Size();
    visual.SubmitDraw(ctx, glm::mat4(1.f));
    const auto &v = queue.InspectRequests();
    Require(v.size() == first + 1 && v.back().SkinnedPrimitive && v.back().BoneMatrices &&
            !v.back().BoneMatrices->empty(), "real skinned rat submission");
  };
  nlohmann::json phases = nlohmann::json::array();
  const auto check = [&](const char *name, size_t poses, size_t detachedMeshes) {
    ActorStorageCensus actors;
    actors.Add(visual);
    const auto actorReport = actors.Report();
    VisualAssetCensus owners;
    const auto resident = cache.InspectOwnedStorage(&owners);
    visual.InspectVisualAssets(owners);
    owners.AddQueue(queue);
    const auto live = owners.Result();
    const auto &palette = live.rows[static_cast<size_t>(VisualAssetKind::Palette)];
    const auto &mesh = live.rows[static_cast<size_t>(VisualAssetKind::Gltf)];
    const auto rig = cache.Load(def.Id, "model.gltf", def.visual.sourceDirectory);
    Require(rig && rig->hasSkin && resident.live == 1 && live.supported &&
            actorReport.at("supported") == true && actorReport.at("palettes") == 1,
            "one live skinned visual with measured scratch");
    const auto expected = GltfPaletteStorage(*rig, poses - 1);
    const auto scratch = actorReport.at("skin_bytes").get<size_t>();
    const auto bytes = scratch + palette.detachedControlBytes + palette.detachedPayloadBytes;
    Require(expected.supported && bytes == expected.requested && palette.detached == poses &&
            palette.references[static_cast<size_t>(VisualAssetOwner::World)] == 1 &&
            palette.references[static_cast<size_t>(VisualAssetOwner::Queue)] == queue.Size() &&
            mesh.cached == 1 && mesh.shared == 1 && mesh.detached == detachedMeshes,
            "unique pose owners plus one scratch across model generations");
    if (poses > 1)
      Require(bytes > GltfPaletteStorage(*rig, poses - 2).requested, "reject omitted pose");
    if (queue.Size() > poses)
      Require(bytes < GltfPaletteStorage(*rig, queue.Size() - 1).requested, "reject per-draw charge");
    phases.push_back({{"phase", name}, {"poses", poses}, {"requests", queue.Size()},
                      {"detached_meshes", detachedMeshes}, {"scratch", scratch}, {"bytes", bytes},
                      {"nodes", rig->nodes.size()}, {"joints", rig->skin.jointNodes.size()}});
  };
  update();
  submit();
  submit();
  const auto &v = queue.InspectRequests();
  Require(v[0].BoneMatrices == v[1].BoneMatrices, "same pose shared across submissions");
  check("shared", 1, 0);
  const auto original = *v.front().BoneMatrices;
  std::weak_ptr<const std::vector<glm::mat4>> first = v.front().BoneMatrices;
  std::weak_ptr<const GltfPrimitiveCpu> oldMesh = v.front().SkinnedPrimitive;
  update();
  submit();
  Require(v[2].BoneMatrices != v[0].BoneMatrices && v[2].SkinnedPrimitive == v[0].SkinnedPrimitive,
          "pose changes independently of mesh");
  check("replacement", 2, 0);
  std::weak_ptr<const std::vector<glm::mat4>> second = v[2].BoneMatrices;
  cache.Clear();
  update();
  submit();
  Require(v[3].SkinnedPrimitive != v[0].SkinnedPrimitive && *v[0].BoneMatrices == original &&
          v[3].BoneMatrices != v[2].BoneMatrices, "reload preserves queued mesh and matrices");
  check("reload", 3, 1);
  std::weak_ptr<const std::vector<glm::mat4>> latest = v[3].BoneMatrices;
  queue.Clear();
  Require(first.expired() && second.expired() && oldMesh.expired() && !latest.expired(),
          "only world pose remains after clear");
  check("release", 1, 0);
  update();
  submit();
  Require(latest.lock() == v.front().BoneMatrices, "unique world pose reused");
  check("reuse", 1, 0);
  return phases;
}

inline nlohmann::json CheckQueueProducers(const std::filesystem::path &root,
                                          const UItemDefinitionStorage *items)
{
  namespace fs = std::filesystem;
  const auto skin = root / "creatures/rat/textures/body.png";
  fs::create_directories(skin.parent_path());
  Require(fs::copy_file(IUPlatformPaths::Current().AssetRoot() / "models/creatures/rat/textures/body.png",
                        skin), "stage original creature texture");
  UCreatureTextureStorage textures;
  Require(textures.LoadFromCreatureAndSkinRoots((root / "creatures").string(), "") &&
          textures.GetTexture("rat/body"), "index uploaded body texture");
  RenderSettings settings{};
  settings.CreatureTexturedParts = settings.CreatureWireframeOverlay = true;
  CreatureDrawQueue queue;
  CreatureDrawContext ctx{&queue, &textures, &settings};
  const glm::mat4 identity(1.f);
  ResolvedCreatureAppearance appearance{};
  appearance.skinTextureOverrides["body"] = "rat/body";
  appearance.Parts.resize(2);
  for (auto &part : appearance.Parts)
    part.textureAssetKey = "rat/body";
  UCreatureVisualRigid rigid;
  rigid.SetAppearance(appearance);
  rigid.SubmitDraw(ctx, identity);
  const auto &v = queue.InspectRequests();
  Require(v.size() == 4 && v[0].Kind == CreatureDrawKind::TexturedPart &&
          v[1].Kind == CreatureDrawKind::TexturedPart && v[2].Kind == CreatureDrawKind::WireframeBox &&
          v[3].Kind == CreatureDrawKind::WireframeBox, "two rigid parts plus overlay");
  UCreatureVisualSprite sprite;
  sprite.SetAppearance(appearance);
  ctx.ArmsOnly = true;
  sprite.SubmitDraw(ctx, identity);
  Require(v.size() == 4, "sprite excluded from arm pass");
  ctx.ArmsOnly = false;
  sprite.SubmitDraw(ctx, identity);
  Require(v.size() == 5 && v.back().Kind == CreatureDrawKind::Billboard &&
          v.back().Texture == textures.GetTexture("rat/body"), "sprite resolves uploaded skin");
  const auto bones = [](const std::string &, glm::mat4 &out) { out = glm::mat4(1.f); return true; };
  std::array<WornArmorPreviewSlot, kWornArmorSlotCount> slots{};
  slots[0].ItemId = "actor_fixture_triangle";
  WornEquipmentDrawer::SubmitPreview(queue, slots, identity, identity, bones);
  Require(v.size() == 7 && v[5].SkeletalMesh && v[5].SkeletalMesh == v[6].SkeletalMesh,
          "two worn attachments share one mesh");
  WornEquipmentDrawer::SubmitWieldedPreview(&queue, nullptr, "actor_fixture_quad", "bucket",
                                           items, identity, identity, bones, false);
  WornEquipmentDrawer::SubmitWieldedPreview(&queue, nullptr, "bucket", "",
                                           items, identity, identity, bones, false);
  Require(v.size() == 10 && v[7].SkeletalMesh && v[8].ItemSurface && v[9].ItemSurface &&
          v[8].ItemSurface != v[9].ItemSurface && v[8].ItemSurface->Asset &&
          v[8].ItemSurface->Asset == v[9].ItemSurface->Asset, "distinct draw states share authored item");
  const auto frame = DynamicMeshStorage::Actors(queue).at("frame_sources");
  Require(frame.at("rigid") == 4 && frame.at("sprite") == 1 && frame.at("worn") == 2 &&
          frame.at("held") == 3 && frame.at("request_upper") == 10 && frame.at("submitted") == 10,
          "four production draw ranges cover all requests");
  const auto census = [&] {
    VisualAssetCensus owners;
    owners.AddQueue(queue);
    return owners.Result();
  };
  const auto live = census();
  const auto &item = live.rows[static_cast<size_t>(VisualAssetKind::Item)];
  const auto &draw = live.rows[static_cast<size_t>(VisualAssetKind::ItemDraw)];
  const auto &mesh = live.rows[static_cast<size_t>(VisualAssetKind::Gltf)];
  const auto role = static_cast<size_t>(VisualAssetOwner::Queue);
  Require(live.supported && live.queueBytes == CreatureQueueStorage::Inspect(queue).retained &&
          item.references[role] == 2 && item.detached == 1 && draw.detached == 2 &&
          mesh.references[role] == 3 && mesh.detached == 2, "charge queue owners once");
  std::weak_ptr<const ItemDrawRequest> state = v.back().ItemSurface;
  queue.Clear();
  const auto empty = census();
  Require(state.expired() && empty.supported && empty.queueBytes == live.queueBytes &&
          empty.rows[static_cast<size_t>(VisualAssetKind::Item)].references[role] == 0 &&
          glGetError() == GL_NO_ERROR, "clear releases request state and retains queue capacity");
  return {{"palette_reload", CheckPaletteReload(ctx)},
          {"frame", frame}, {"queue_bytes", live.queueBytes}, {"item_owners", item.detached},
          {"draw_states", draw.detached}, {"mesh_owners", mesh.detached}};
}

inline nlohmann::json Run(const std::filesystem::path &reportPath, UWorld &world)
{
  creature_item_icon_fixture::PlatformFixture platform;
  const auto root = std::filesystem::absolute(reportPath.string() + ".actor-gpu");
  Require(std::filesystem::create_directory(root), "create isolated legacy actor meshes");
  const auto triangle = root / "triangle.gltf";
  const auto quad = root / "quad.gltf";
  const auto bucket = IUPlatformPaths::Current().AssetRoot() / "models/items/bucket/model.gltf";
  preview_gpu_storage_fixture::WriteLegacy(triangle, false);
  preview_gpu_storage_fixture::WriteLegacy(quad, true);
  for (const auto &[id, model] : {std::pair{"actor_fixture_triangle", triangle},
                                  std::pair{"actor_fixture_quad", quad}, std::pair{"bucket", bucket}})
  {
    std::ofstream out(root / (std::string(id) + ".json"));
    out << nlohmann::json{{"id", id}, {"model", model.generic_string()}};
    Require(bool(out), "write controlled held item definition");
  }
  auto items = std::make_shared<UItemDefinitionStorage>();
  items->Load(root.string());
  struct RestoreItems
  {
    const UItemDefinitionStorage *previous = WornEquipmentDrawer::ItemDefinitions();
    ~RestoreItems() { WornEquipmentDrawer::SetItemDefinitions(previous); }
  } restoreItems;
  WornEquipmentDrawer::SetItemDefinitions(items.get());

  const UGlStateScope state(kGlMaskFpViewmodel3D);
  const auto producers = CheckQueueProducers(root, items.get());
  PreviewRenderTarget target;
  Require(target.Initialize(96), "initialize a small real GL draw target");
  auto shaders = std::make_shared<UShaderManager>();
  auto shader = shaders->CreateShader("actor_gpu_fixture", "shaders/vshader.glsl", "shaders/fshader.glsl");
  Require(shader && shader->IsValid(), "load actual legacy mesh shader");
  UCreatureDrawPass worldDraw;
  auto &cache = CreatureMeshGpuCache::Instance();
  struct Retire
  {
    CreatureMeshGpuCache &cache;
    UCreatureDrawPass &pass;
    ~Retire() { pass.DestroyBuffers(); cache.DestroyAll(); }
  } cleanup{cache, worldDraw};
  cache.DestroyAll();
  const auto meshLifetime = CheckMeshLifetime(cache);
  Require(worldDraw.InitBuffers(*shaders), "initialize actual actor part and palette stores");
  const auto asset = FindItemSurfaceAsset(bucket, UItemDefinitionStorage::ContentRevision());
  Require(bool(asset), "load an authored held item from the live assets");
  size_t expectedVertices{}, expectedIndices{};
  for (const auto &primitive : asset->Primitives)
  {
    expectedVertices += primitive.Vertices.size() * sizeof(float);
    expectedIndices += primitive.Indices.size() * sizeof(unsigned);
  }
  const auto bytes = [](const TerrainGpuBufferSnapshot &s, Role role) {
    return s.roles[static_cast<size_t>(role)].bytes;
  };
  const auto worldBuffers = [&] {
    TerrainGpuBufferCensus out;
    worldDraw.InspectGpuBuffers(out);
    InspectCreatureBonePaletteGpu(out);
    return out;
  };
  const auto cold = worldBuffers().Read();
  Require(bytes(cold, Role::CreaturePartVertices) == 1440 && bytes(cold, Role::CreaturePartIndices) == 432 &&
              bytes(cold, Role::CreaturePalette) == 6144, "measure the real part buffers and shared palette before actor draw");
  glBindFramebuffer(GL_FRAMEBUFFER, target.Framebuffer);
  glViewport(0, 0, 96, 96);
  ItemDrawRequest request;
  request.Asset = asset;
  request.Path = bucket;
  request.State = EvaluateItemVisualState(*asset, {});
  UWorldRenderReadAdapter worldView(world);
  worldDraw.DrawItemSurface(request, worldView);
  const auto held = worldBuffers();
  const auto drawn = held.Read();
  Require(bytes(drawn, Role::WorldHeldSurfaceVertices) == expectedVertices &&
              bytes(drawn, Role::WorldHeldSurfaceIndices) == expectedIndices && expectedVertices && expectedIndices,
          "world held-item renderer reports both stores from the exact authored item");

  const auto equip = [&](const char *id) {
    WornEquipmentDrawer::SubmitWieldedPreview(nullptr, shader.get(), id, "", items.get(), glm::mat4(1.f),
        glm::mat4(1.f), [](const std::string &, glm::mat4 &matrix) { matrix = glm::mat4(1.f); return true; }, true);
  };
  equip("actor_fixture_triangle");
  const auto equipment = [&] {
    TerrainGpuBufferCensus out;
    cache.InspectGpuBuffers(out);
    return out;
  }();
  const auto equipTriangle = equipment.Read();
  Require(equipTriangle.total.objects == 2 && bytes(equipTriangle, Role::EquipmentScratchVertices) == 60 &&
              bytes(equipTriangle, Role::EquipmentScratchIndices) == 12, "actual legacy equipment draw uses the shared stream");
  const auto sourceBindings = shared_content_preview_fixture::ReadCallerState();
  equip("actor_fixture_quad");
  const auto equipQuad = equipment.Read();
  Require(equipQuad.total.objects == 2 && bytes(equipQuad, Role::EquipmentScratchVertices) == 80 &&
              bytes(equipQuad, Role::EquipmentScratchIndices) == 24 &&
              shared_content_preview_fixture::ReadCallerState().array == sourceBindings.array,
          "larger legacy equipment reuses the same names while preserving the caller array binding");
  {
    auto &refused = preview_gpu_storage_fixture::RefuseStreamUpload::refused;
    refused = false;
    preview_gpu_storage_fixture::RefuseStreamUpload reject(GL_ELEMENT_ARRAY_BUFFER);
    GLuint query{};
    glGenQueries(1, &query);
    glBeginQuery(GL_PRIMITIVES_GENERATED, query);
    equip("actor_fixture_quad");
    glEndQuery(GL_PRIMITIVES_GENERATED);
    GLuint generated{};
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &generated);
    glDeleteQueries(1, &query);
    Require(refused && !generated && equipment.Read().total.bytes == equipQuad.total.bytes,
            "a real rejected same-size equipment upload issues no stale draw");
  }
  equip("actor_fixture_triangle");
  Require(equipment.Read().total.bytes == equipTriangle.total.bytes && glGetError() == GL_NO_ERROR,
          "the shared stream recovers after rejection");

  UFpViewmodelRenderer first(items, {}, {}, {}, shaders);
  UFpViewmodelRenderer second(items, {}, {}, {}, shaders);
  Require(first.Initialize() && second.Initialize(), "initialize two real first-person owners");
  const auto draw = [&](UFpViewmodelRenderer &renderer, const char *id) {
    InventoryEntryRef entry;
    entry.empty = false;
    entry.kind = InventoryEntryKind::Item;
    entry.count = 1;
    entry.Id = id;
    FpViewmodelDrawParams params;
    params.Active = &entry;
    params.FramebufferW = params.FramebufferH = 96;
    params.TargetFramebuffer = target.Framebuffer;
    renderer.DrawWorldOverlay(params);
  };
  const auto viewmodel = [](UFpViewmodelRenderer &renderer) {
    TerrainGpuBufferCensus out;
    renderer.InspectActorGpuBuffers(out);
    return out;
  };
  draw(first, "actor_fixture_triangle");
  draw(second, "actor_fixture_quad");
  const auto firstNames = viewmodel(first);
  const auto secondNames = viewmodel(second);
  const auto firstLive = firstNames.Read();
  const auto secondLive = secondNames.Read();
  Require(bytes(firstLive, Role::ViewmodelScratchVertices) == 60 && bytes(firstLive, Role::ViewmodelScratchIndices) == 12 &&
              bytes(secondLive, Role::ViewmodelScratchVertices) == 80 && bytes(secondLive, Role::ViewmodelScratchIndices) == 24,
          "two viewmodels own separate legacy geometry stores");
  draw(first, "bucket");
  const auto firstWithSurfaceNames = viewmodel(first);
  const auto firstWithSurface = firstWithSurfaceNames.Read();
  Require(bytes(firstWithSurface, Role::ViewmodelSurfaceVertices) == expectedVertices &&
              bytes(firstWithSurface, Role::ViewmodelSurfaceIndices) == expectedIndices,
          "first-person authored buffers match the same independent asset layout");
  first.Shutdown();
  Require(firstWithSurfaceNames.Read().namesWithoutObject == firstWithSurface.total.objects &&
              secondNames.Read().total.bytes == secondLive.total.bytes, "closing one viewmodel retires only its own names");
  cache.DestroyAll();
  Require(equipment.Read().namesWithoutObject == 2 && secondNames.Read().total.bytes == secondLive.total.bytes,
          "shared equipment retirement leaves a separate viewmodel alive");
  second.Shutdown();
  worldDraw.DestroyBuffers();
  const auto retired = held.Read();
  Require(secondNames.Read().namesWithoutObject == secondLive.total.objects &&
              retired.namesWithoutObject == drawn.total.objects && !worldBuffers().Read().references &&
              glGetError() == GL_NO_ERROR, "world teardown retires held surfaces, part meshes and the palette");

  return {{"status", "PASS"}, {"cold_world", DescribeActorGpuBuffers(cold)}, {"world_held", DescribeActorGpuBuffers(drawn)},
          {"equipment_triangle", DescribeActorGpuBuffers(equipTriangle)}, {"equipment_quad", DescribeActorGpuBuffers(equipQuad)},
          {"first_viewmodel", DescribeActorGpuBuffers(firstWithSurface)}, {"second_viewmodel", DescribeActorGpuBuffers(secondLive)},
          {"mesh_lifetime", meshLifetime}, {"queue_producers", producers},
          {"authored_extents", {expectedVertices, expectedIndices}},
          {"retired_world_names", retired.namesWithoutObject},
          {"same_size_refusal_retried", true}, {"independent_viewmodel_retirement", true}};
}
} // namespace cutum::actor_gpu_storage_fixture
