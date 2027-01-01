#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"

#include "Core/Platform/IUPlatformPaths.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonTypes.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/CreatureDrawRequest.h"
#include "Creatures/Visual/CreatureEquipmentFit.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemDrawRequest.h"
#include "Render/Items/ItemGltfTextureCache.h"
#include "Items/ItemInspectionSource.h"
#include "Items/ItemPresentationMath.h"
#include "Items/ItemVisualDefaults.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Items/LegacyVisualAssetCache.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Items/LegacyGltfMeshCache.h"
#include "Gpu/GlIncludes.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{
namespace
{

constexpr const char *kSlotBones[4][3] = {
    {"hat", "head", nullptr},         // head
    {"body", nullptr, nullptr},       // chest
    {"leftLeg", "rightLeg", nullptr}, // legs
    {"leftLeg", "rightLeg", nullptr}, // feet
};

struct WearLocal
{
  std::vector<std::string> bones;
  glm::vec3 offset{0.f};
  glm::vec3 eulerDeg{0.f};
  float scale{1.f};
  bool boneVolume{false};
  bool hasFitBounds{false};
  glm::vec3 fitLow{0.f}, fitHigh{0.f};
};

WearLocal DefaultWear(size_t slot)
{
  WearLocal w;
  for (int i = 0; i < 3 && kSlotBones[slot][i]; ++i)
  {
    w.bones.emplace_back(kSlotBones[slot][i]);
  }
  if (slot == 3) // feet
  {
    w.offset = glm::vec3(0.f, -0.15f, 0.f);
    w.scale = 0.85f;
  }
  return w;
}

WearLocal LoadWear(const std::string &itemId, size_t slot)
{
  WearLocal w = DefaultWear(slot);
  IUPlatformPaths *paths = IUPlatformPaths::TryGet();
  if (!paths)
  {
    return w;
  }
  std::string rel =
      itemId.rfind("acc:", 0) == 0
          ? "models/creatures/human/accessories/" + itemId.substr(4) +
                "/wear.json"
          : "models/items/" + itemId + "/wear.json";
  if (const auto *source = FindItemInspectionSource(itemId))
  {
    const auto sidecar = source->Path.parent_path() / "wear.json";
    if (std::filesystem::is_regular_file(sidecar))
      rel = sidecar.generic_string();
  }
  std::string text;
  if (!paths->ReadAssetText(rel, text))
  {
    return w;
  }
  try
  {
    const nlohmann::json j = nlohmann::json::parse(text);
    w.boneVolume = j.value("fit_mode", std::string()) == "bone_volume";
    if (j.contains("fit_bounds"))
    {
      const auto &b = j["fit_bounds"];
      if (b.contains("low") && b.contains("high") && b["low"].size() == 3 &&
          b["high"].size() == 3)
      {
        for (size_t axis = 0; axis < 3; ++axis)
        {
          w.fitLow[axis] = b["low"][axis].get<float>();
          w.fitHigh[axis] = b["high"][axis].get<float>();
        }
        w.hasFitBounds =
            glm::all(glm::greaterThan(w.fitHigh, w.fitLow)) &&
            glm::all(glm::lessThan(glm::abs(w.fitLow), glm::vec3(1e6f))) &&
            glm::all(glm::lessThan(glm::abs(w.fitHigh), glm::vec3(1e6f)));
      }
    }
    if (j.contains("bones") && j["bones"].is_array())
    {
      w.bones.clear();
      for (const auto &b : j["bones"])
      {
        w.bones.push_back(b.get<std::string>());
      }
    }
    if (j.contains("offset") && j["offset"].is_array() &&
        j["offset"].size() >= 3)
    {
      w.offset =
          glm::vec3(j["offset"][0].get<float>(), j["offset"][1].get<float>(),
                    j["offset"][2].get<float>());
    }
    if (j.contains("euler_deg") && j["euler_deg"].is_array() &&
        j["euler_deg"].size() >= 3)
    {
      w.eulerDeg = glm::vec3(j["euler_deg"][0].get<float>(),
                             j["euler_deg"][1].get<float>(),
                             j["euler_deg"][2].get<float>());
    }
    w.scale = j.value("scale", w.scale);
  }
  catch (...)
  {
  }
  return w;
}

// Inspecting a cold renderer must not allocate hash buckets or sentinels.
template<class Value>
struct EquipmentMetadata
{
  std::mutex mutex;
  std::optional<std::unordered_map<std::string, Value>> table;
  uint64_t revision{};

  auto &Current()
  {
    if (!table)
      table.emplace();
    SyncItemModelCache(*table, revision);
    return *table;
  }

  template<class Measure>
  void Inspect(VisualAssetCensus &census, size_t index, Measure measure)
  {
    const std::lock_guard lock(mutex);
    StlSourceStorage bytes;
    if (table)
    {
      bytes.Hash(*table);
      for (const auto &[key, value] : *table)
      {
        bytes.Text(key);
        measure(bytes, value);
      }
    }
    census.AddEquipmentMetadata(index, table ? table->size() : 0, sizeof(*this), bytes);
  }
};

EquipmentMetadata<std::string> wornPaths, resolvedPaths;
const UItemDefinitionStorage *resolvedDefinitions = nullptr;

std::string ResolveWornGltfRel(const std::string &itemId,
                               IUPlatformPaths &paths)
{
  const std::lock_guard lock(wornPaths.mutex);
  auto &cache = wornPaths.Current();
  const auto found = cache.find(itemId);
  if (found != cache.end())
    return found->second;
  std::string result, text;
  const bool isAccessory = itemId.rfind("acc:", 0) == 0;
  const std::string accId = isAccessory ? itemId.substr(4) : std::string{};
  const std::string wearPath =
      isAccessory
          ? "models/creatures/human/accessories/" + accId + "/wear.json"
          : "models/items/" + itemId + "/wear.json";
  if (paths.ReadAssetText(wearPath, text))
  {
    try
    {
      const auto j = nlohmann::json::parse(text);
      const std::filesystem::path model(j.value("model", std::string()));
      // A worn variant is an explicit sibling asset, never a root/path
      // override.
      if (!model.empty() && model == model.filename() &&
          model.extension() == ".gltf")
      {
        const auto baseDir =
            isAccessory
                ? (std::filesystem::path("models/creatures/human/accessories") /
                   accId)
                : (std::filesystem::path("models/items") / itemId);
        const auto rel = (baseDir / model).generic_string();
        if (paths.AssetExists(rel))
          result = rel;
      }
    }
    catch (...)
    {
    }
  }
  cache[itemId] = result;
  return result;
}

std::string ResolveGltfRelUncached(const std::string &itemId, bool worn,
                                   const UItemDefinitionStorage *items)
{
  IUPlatformPaths *paths = IUPlatformPaths::TryGet();
  if (!paths || itemId.empty())
  {
    return {};
  }
  if (worn)
  {
    const auto rel = ResolveWornGltfRel(itemId, *paths);
    if (!rel.empty())
      return rel;
  }
  auto endsWithIgnoreCase = [](const std::string &s, const char *suf)
  {
    const size_t n = std::char_traits<char>::length(suf);
    if (s.size() < n)
    {
      return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
      const char a = static_cast<char>(
          std::tolower(static_cast<unsigned char>(s[s.size() - n + i])));
      const char b =
          static_cast<char>(std::tolower(static_cast<unsigned char>(suf[i])));
      if (a != b)
      {
        return false;
      }
    }
    return true;
  };
  if (items)
  {
    if (const ItemDefinition *def = items->Get(itemId))
    {
      if (!def->ModelPath.empty() &&
          (endsWithIgnoreCase(def->ModelPath, ".gltf") ||
           endsWithIgnoreCase(def->ModelPath, ".glb")) &&
          paths->AssetExists(def->ModelPath))
      {
        return def->ModelPath;
      }
    }
  }
  if (itemId.rfind("acc:", 0) == 0)
  {
    const std::string sibling =
        (std::filesystem::path("models/creatures/human/accessories") /
         itemId.substr(4) / "model.gltf")
            .generic_string();
    return paths->AssetExists(sibling) ? sibling : std::string{};
  }
  const std::string sibling =
      (std::filesystem::path("models/items") / itemId / "model.gltf")
          .generic_string();
  if (paths->AssetExists(sibling))
  {
    return sibling;
  }
  return {};
}

std::string ResolveGltfRel(const std::string &itemId, bool worn,
                           const UItemDefinitionStorage *items)
{
  const std::lock_guard lock(resolvedPaths.mutex);
  auto &cache = resolvedPaths.Current();
  if (resolvedDefinitions != items)
  {
    cache.clear();
    resolvedDefinitions = items;
  }
  const auto key = itemId + (worn ? "|wear" : "|held");
  if (const auto found = cache.find(key); found != cache.end())
    return found->second;
  const auto resolved = ResolveGltfRelUncached(itemId, worn, items);
  if (!resolved.empty())
    cache.emplace(key, resolved);
  return resolved;
}

std::filesystem::path ResolveGltfAbs(const std::string &itemId, bool worn,
                                     const UItemDefinitionStorage *items)
{
  IUPlatformPaths *paths = IUPlatformPaths::TryGet();
  if (const auto *source = FindItemInspectionSource(itemId))
    return source->Path;
  const std::string rel = ResolveGltfRel(itemId, worn, items);
  if (!paths || rel.empty())
  {
    return {};
  }
  return paths->AssetRoot() / rel;
}

BoneSkeletonCubeMeshCpu BuildBoxMesh(const glm::vec3 &center,
                                     const glm::vec3 &size)
{
  BoneSkeletonCubeMeshCpu mesh;
  const float hx = std::max(0.01f, size.x) * 0.5f;
  const float hy = std::max(0.01f, size.y) * 0.5f;
  const float hz = std::max(0.01f, size.z) * 0.5f;
  const glm::vec3 c = center;
  const float corners[8][3] = {
      {c.x - hx, c.y - hy, c.z - hz}, {c.x + hx, c.y - hy, c.z - hz},
      {c.x + hx, c.y + hy, c.z - hz}, {c.x - hx, c.y + hy, c.z - hz},
      {c.x - hx, c.y - hy, c.z + hz}, {c.x + hx, c.y - hy, c.z + hz},
      {c.x + hx, c.y + hy, c.z + hz}, {c.x - hx, c.y + hy, c.z + hz},
  };
  const int faces[6][4] = {{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 5, 1, 0},
                           {3, 2, 6, 7}, {4, 0, 3, 7}, {1, 5, 6, 2}};
  const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  mesh.interleavedPosUv.reserve(6 * 4 * 5);
  mesh.indices.reserve(6 * 6);
  unsigned base = 0;
  for (const auto &face : faces)
  {
    for (int i = 0; i < 4; ++i)
    {
      const auto &p = corners[face[i]];
      mesh.interleavedPosUv.push_back(p[0]);
      mesh.interleavedPosUv.push_back(p[1]);
      mesh.interleavedPosUv.push_back(p[2]);
      mesh.interleavedPosUv.push_back(uvs[i][0]);
      mesh.interleavedPosUv.push_back(uvs[i][1]);
    }
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base + 3);
    base += 4;
  }
  return mesh;
}

// Publish only after construction. A cold census must not build the mesh,
// and ordinary submissions use the function-local static without locking.
std::mutex looseCubeMutex;
std::shared_ptr<const LegacyItemPartsMesh> looseCubeOwner;

const std::shared_ptr<const LegacyItemPartsMesh> &LooseCube()
{
  static const auto &cube = []() -> const std::shared_ptr<const LegacyItemPartsMesh> &
  {
    auto mesh = BuildBoxMesh(glm::vec3(0), glm::vec3(1));
    const int slots[] = {2, 0, 5, 4, 3, 1};
    for (size_t vertex = 0; vertex < 24; ++vertex)
    {
      auto &u = mesh.interleavedPosUv[vertex * 5 + 3];
      auto &v = mesh.interleavedPosUv[vertex * 5 + 4];
      u = (slots[vertex / 4] + u) / 6.f;
      v = 1 - v;
    }
    auto parts = std::make_shared<LegacyItemPartsMesh>();
    parts->meshes.push_back(std::move(mesh));
    const std::lock_guard lock(looseCubeMutex);
    looseCubeOwner = std::move(parts);
    return looseCubeOwner;
  }();
  return cube;
}

std::vector<BoneSkeletonCubeMeshCpu>
LoadPartsMeshes(const std::string &itemId, const UItemDefinitionStorage *items)
{
  std::vector<BoneSkeletonCubeMeshCpu> out;
  IUPlatformPaths *paths = IUPlatformPaths::TryGet();
  if (!paths || itemId.empty())
  {
    return out;
  }
  std::string rel;
  if (items)
  {
    if (const ItemDefinition *def = items->Get(itemId))
    {
      if (!def->ModelPath.empty() && def->ModelPath.size() > 5 &&
          def->ModelPath.substr(def->ModelPath.size() - 5) == ".json" &&
          paths->AssetExists(def->ModelPath))
      {
        rel = def->ModelPath;
      }
    }
  }
  if (rel.empty())
  {
    const std::string sibling =
        (std::filesystem::path("models/items") / (itemId + ".json"))
            .generic_string();
    if (paths->AssetExists(sibling))
    {
      rel = sibling;
    }
  }
  if (rel.empty())
  {
    return out;
  }
  std::string text;
  if (!paths->ReadAssetText(rel, text))
  {
    return out;
  }
  try
  {
    const nlohmann::json data = nlohmann::json::parse(text);
    if (!data.contains("parts") || !data["parts"].is_array())
    {
      return out;
    }
    for (const auto &part : data["parts"])
    {
      glm::vec3 off(0.f);
      glm::vec3 sz(0.2f);
      if (part.contains("offset") && part["offset"].is_array() &&
          part["offset"].size() >= 3)
      {
        off = glm::vec3(part["offset"][0].get<float>(),
                        part["offset"][1].get<float>(),
                        part["offset"][2].get<float>());
      }
      if (part.contains("size") && part["size"].is_array() &&
          part["size"].size() >= 3)
      {
        sz = glm::vec3(part["size"][0].get<float>(),
                       part["size"][1].get<float>(),
                       part["size"][2].get<float>());
      }
      out.push_back(BuildBoxMesh(off, sz));
    }
  }
  catch (...)
  {
    out.clear();
  }
  return out;
}

void DrawMeshImmediateOrQueue(CreatureDrawQueue *queue, UShaderProgram *shader,
                              const glm::mat4 &mvp, GLuint tex,
                              const BoneSkeletonCubeMeshCpu &mesh,
                              bool immediate,
                              const std::shared_ptr<const void> &meshOwner,
                              const glm::mat4 *world_model = nullptr)
{
  if (mesh.interleavedPosUv.empty() || mesh.indices.empty())
  {
    return;
  }
  if (immediate && shader)
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    shader->Use();
    shader->SetInt("texture0", 0);
    shader->SetMat4("mvp_matrix", mvp);
    CreatureMeshGpuCache::Instance().DrawLegacyEquipment(mesh);
    return;
  }
  if (queue)
  {
    CreatureDrawRequest req;
    req.Kind = CreatureDrawKind::SkeletalMesh;
    req.Mvp = mvp;
    req.Texture = tex;
    req.SkeletalMesh = {meshOwner, &mesh};
    if (world_model)
    {
      glm::vec3 low, high;
      if (CreatureMeshLocalClipBounds(mesh, low, high))
        req.WorldBounds = TransformDrawWorldBounds(low, high, *world_model);
    }
    queue->Push(std::move(req));
  }
}

LegacyVisualAssetCache<const LegacyItemPartsMesh> &EquipmentPartsAssets()
{
  static LegacyVisualAssetCache<const LegacyItemPartsMesh> cache;
  return cache;
}

std::shared_ptr<CreatureGltfMeshAsset>
LoadItemGltf(const std::string &itemId, bool worn,
             const UItemDefinitionStorage *items)
{
  const std::filesystem::path absPath = ResolveGltfAbs(itemId, worn, items);
  if (absPath.empty())
  {
    return {};
  }
  return SharedLegacyGltfAssets().Get(absPath.generic_string(), [&]()
  {
    return CreatureGltfLoader::LoadFromFile(absPath.string());
  });
}

GLuint SolidColorTex(const std::string &itemId)
{
  return ItemGltfTextureCache::Instance().EquipmentFallback(itemId);
}

glm::mat4 WearLocalMatrix(const WearLocal &w)
{
  glm::mat4 m = glm::translate(glm::mat4(1.f), w.offset);
  m = glm::rotate(m, glm::radians(w.eulerDeg.x), glm::vec3(1, 0, 0));
  m = glm::rotate(m, glm::radians(w.eulerDeg.y), glm::vec3(0, 1, 0));
  m = glm::rotate(m, glm::radians(w.eulerDeg.z), glm::vec3(0, 0, 1));
  m = glm::scale(m, glm::vec3(w.scale));
  return m;
}

glm::mat4 FitGltfToBone(const CreatureGltfMeshAsset &asset, float targetSize)
{
  glm::vec3 minV(1e9f), maxV(-1e9f);
  for (const GltfPrimitiveCpu &prim : asset.primitives)
  {
    const auto &posUv = prim.mesh.interleavedPosUv;
    for (size_t i = 0; i + 4 < posUv.size(); i += 5)
    {
      const glm::vec3 p(posUv[i], posUv[i + 1], posUv[i + 2]);
      minV = glm::min(minV, p);
      maxV = glm::max(maxV, p);
    }
  }
  if (minV.x > maxV.x)
  {
    return glm::mat4(1.f);
  }
  const glm::vec3 center = (minV + maxV) * 0.5f;
  const glm::vec3 ext = maxV - minV;
  const float maxExtent =
      std::max(1e-5f, std::max(ext.x, std::max(ext.y, ext.z)));
  const float scale = targetSize / maxExtent;
  return glm::scale(glm::mat4(1.f), glm::vec3(scale)) *
         glm::translate(glm::mat4(1.f), -center);
}

std::shared_ptr<const ItemRenderAsset>
FindSurface(const std::filesystem::path &path)
{
  const auto *source = item_inspection_detail::Current;
  if (source && source->Path == path)
    return source->Asset;
  return path.empty() ? nullptr
                      : FindItemSurfaceAsset(
                            path, UItemDefinitionStorage::ContentRevision());
}
void QueueItemSurface(CreatureDrawQueue *queue,
                      const std::shared_ptr<const ItemRenderAsset> &asset,
                      const std::filesystem::path &path, const glm::mat4 &vp,
                      const glm::mat4 &model, bool loose = false,
                      const ItemVisualInputs &inputs = {},
                      const std::string &visibleRoot = {},
                      uint64_t light_sample_instance = 0)
{
  if (!queue)
    throw std::logic_error("Item surfaces require the shared draw queue");
  auto item = std::make_shared<ItemDrawRequest>();
  item->Asset = asset;
  item->Path = path;
  item->LightSampleInstance = light_sample_instance;
  item->ViewProjection = vp;
  item->Model = model;
  item->State = EvaluateItemVisualState(*asset, inputs);
  if (!visibleRoot.empty())
    item->State.VisibleRoots.insert(visibleRoot);
  const auto bounds = ItemVisualBounds(*asset, item->State);
  item->Low = bounds.first;
  item->High = bounds.second;
  if (loose)
    item->LightSamplePosition = glm::vec3(model[3]);
  CreatureDrawRequest request;
  request.Kind = CreatureDrawKind::ItemSurface;
  request.Mvp = vp * model;
  request.ItemSurface = std::move(item);
  queue->Push(std::move(request));
}

struct WornItemLocal
{
  WearLocal wear;
  glm::mat4 fit{1.f};
  glm::vec3 itemLow{0.f}, itemHigh{0.f};
};

EquipmentMetadata<std::shared_ptr<WornItemLocal>> wearFits;

// wear.json parsing and the mesh-extent fit walk are per-item constants:
// build them once per (item, slot), drop on item definition reloads like the
// other item model caches (SyncItemModelCache).
const WornItemLocal &CachedWornItemLocal(const std::string &itemId, size_t slot,
                                         const UItemDefinitionStorage *items)
{
  const std::lock_guard lock(wearFits.mutex);
  auto &cache = wearFits.Current();
  const std::string key =
      ItemInspectionCacheKey(itemId) + "|" + std::to_string(slot);
  const auto it = cache.find(key);
  if (it != cache.end())
  {
    return *it->second;
  }
  auto entry = std::make_shared<WornItemLocal>();
  entry->wear = LoadWear(itemId, slot);
  if (const auto surface = FindSurface(ResolveGltfAbs(itemId, true, items)))
  {
    entry->itemLow = surface->Low;
    entry->itemHigh = surface->High;
    const auto extent = surface->High - surface->Low;
    const float scale = (slot == 0 ? .55f : .7f) /
                        std::max({extent.x, extent.y, extent.z, .0001f});
    entry->fit =
        glm::scale(glm::mat4(1), glm::vec3(scale)) *
        glm::translate(glm::mat4(1), -(surface->Low + surface->High) * .5f);
  }
  else if (const auto asset = LoadItemGltf(itemId, true, items))
  {
    entry->fit = FitGltfToBone(*asset, slot == 0 ? 0.55f : 0.7f);
    entry->itemLow = glm::vec3(1e9f);
    entry->itemHigh = glm::vec3(-1e9f);
    for (const auto &primitive : asset->primitives)
      for (const auto index : primitive.mesh.indices)
      {
        const size_t i = static_cast<size_t>(index) * 5;
        const auto &v = primitive.mesh.interleavedPosUv;
        const glm::vec3 p(v[i], v[i + 1], v[i + 2]);
        entry->itemLow = glm::min(entry->itemLow, p);
        entry->itemHigh = glm::max(entry->itemHigh, p);
      }
  }
  if (entry->wear.hasFitBounds)
  {
    entry->itemLow = entry->wear.fitLow;
    entry->itemHigh = entry->wear.fitHigh;
  }
  cache[key] = entry;
  return *entry;
}

void SubmitAuthoredWear(CreatureDrawQueue *queue,
                        const std::shared_ptr<const ItemRenderAsset> &asset,
                        const std::filesystem::path &path, size_t slot,
                        const glm::mat4 &vp, const glm::mat4 &body,
                        const glm::mat4 &adjust, BoneMatrixLookupView bones,
                        BoneBoundsLookupView bounds)
{
  for (const auto &section : asset->WearSections)
  {
    if (section.Slot != slot)
      continue;
    CreatureDrawQueue::SourceRange attachments(queue, DrawSource::Worn, section.Bones.size());
    for (const auto &bone : section.Bones)
    {
      glm::mat4 pose(1.f);
      glm::vec3 low, high;
      if (!bones(bone, pose) || !bounds || !bounds(bone, low, high))
        continue;
      auto region = CreatureWearRegion(slot, low, high);
      if (section.Region == "full")
        region = {low - glm::vec3(.026f, 0, .026f),
                  high + glm::vec3(.026f, 0, .026f)};
      else if (section.Region == "waist")
        region = {low - glm::vec3(.03f, 0, .03f),
                  glm::vec3(high.x + .03f, low.y + (high.y - low.y) * .16f,
                            high.z + .03f)};
      const auto fit =
          ItemWearSectionMatrix(section, region.first, region.second);
      QueueItemSurface(queue, asset, path, vp, body * pose * adjust * fit,
                       false, {}, section.Node);
    }
  }
}

void SubmitItemOnBones(CreatureDrawQueue *queue, UShaderProgram *shader,
                       const std::string &itemId, size_t slot,
                       const glm::mat4 &viewProj, const glm::mat4 &bodyMat,
                       BoneMatrixLookupView bones, bool immediate,
                       BoneBoundsLookupView bounds,
                       const UItemDefinitionStorage *items,
                       NaturalWornBodyFieldAudit::LegacyWornWitness *legacy = nullptr)
{
  if (itemId.empty())
  {
    return;
  }
  const auto surfacePath = ResolveGltfAbs(itemId, true, items);
  const auto surface = FindSurface(surfacePath);
  auto asset = surface ? nullptr : LoadItemGltf(itemId, true, items);
  if (surface && !surface->WearSections.empty())
  {
    SubmitAuthoredWear(
        queue, surface, surfacePath, slot, viewProj, bodyMat,
        WearLocalMatrix(CachedWornItemLocal(itemId, slot, items).wear), bones,
        bounds);
    return;
  }
  if (!surface && (!asset || asset->primitives.empty()))
  {
    return;
  }
  const WornItemLocal &worn = CachedWornItemLocal(itemId, slot, items);
  const std::filesystem::path gltfAbs = surfacePath;
  const GLuint fallbackTex = SolidColorTex(itemId);
  if (surface)
    legacy = nullptr;
  if (legacy)
  {
    ++legacy->Admissions;
    legacy->Path = gltfAbs;
    legacy->ViewProjection = viewProj;
    legacy->Fit = worn.fit;
    legacy->SourceLow = worn.itemLow;
    legacy->SourceHigh = worn.itemHigh;
    const auto &wear = worn.wear;
    const auto *paths = IUPlatformPaths::TryGet();
    legacy->DefaultWear = paths && !FindItemInspectionSource(itemId) &&
        !paths->AssetExists("models/items/" + itemId + "/wear.json") &&
        wear.bones.size() == 2 && wear.bones[0] == "hat" && wear.bones[1] == "head" &&
        wear.offset == glm::vec3(0.f) && wear.eulerDeg == glm::vec3(0.f) &&
        wear.scale == 1.f && !wear.boneVolume && !wear.hasFitBounds;
  }

  auto wearBones = worn.wear.bones;
  bool articulatedLegs = false;
  if (slot == 2)
    for (const auto &name : worn.wear.bones)
    {
      const std::string shin = name == "rightLeg"  ? "rightShin"
                               : name == "leftLeg" ? "leftShin"
                                                   : "";
      glm::mat4 probe(1.f);
      if (!shin.empty() && bones(shin, probe))
      {
        wearBones.push_back(shin);
        articulatedLegs = true;
      }
    }
  CreatureDrawQueue::SourceRange wornRange(queue, DrawSource::Worn, wearBones.size(),
                                          surface ? 1 : asset->primitives.size());
  for (const std::string &originalBone : wearBones)
  {
    std::string boneName = originalBone;
    glm::mat4 boneMat(1.f);
    if (slot == 3 && (boneName == "rightLeg" || boneName == "leftLeg"))
    {
      const std::string foot =
          boneName == "rightLeg" ? "rightFoot" : "leftFoot";
      if (bones(foot, boneMat))
        boneName = foot;
    }
    if (!bones(boneName, boneMat))
    {
      continue;
    }
    glm::mat4 fit = worn.fit;
    glm::vec3 low, high;
    if (worn.wear.boneVolume && bounds && bounds(boneName, low, high))
    {
      auto region = CreatureWearRegion(slot, low, high);
      if (articulatedLegs ||
          (slot == 3 && boneName.find("Foot") != std::string::npos))
      {
        const float pad = articulatedLegs ? .03f : .026f;
        region = {low - glm::vec3(pad, 0.f, pad),
                  high + glm::vec3(pad, 0.f, pad)};
      }
      fit = FitCreatureWearToRegion(worn.itemLow, worn.itemHigh, region);
    }
    const glm::mat4 wearLocal = WearLocalMatrix(worn.wear);
    const glm::mat4 local = wearLocal * fit;
    const glm::mat4 model = bodyMat * boneMat * local;
    if (surface)
    {
      QueueItemSurface(queue, surface, surfacePath, viewProj, model);
      continue;
    }
    const glm::mat4 mvp = viewProj * model;
    const size_t attachment = legacy ? legacy->AttachmentCount++ : 0;
    if (legacy && attachment < legacy->Attachments.size())
    {
      legacy->WearLocal = wearLocal;
      auto &witness = legacy->Attachments[attachment];
      witness.Bone = boneName;
      witness.World = bodyMat * boneMat;
      witness.Model = model;
    }
    for (const GltfPrimitiveCpu &prim : asset->primitives)
    {
      if (prim.mesh.interleavedPosUv.empty() || prim.mesh.indices.empty())
      {
        continue;
      }
      GLuint tex = 0;
      if (!gltfAbs.empty())
      {
        tex = ItemGltfTextureCache::Instance().Get(gltfAbs, prim.textureStem);
      }
      const bool fileTexture = tex != 0;
      if (tex == 0)
      {
        tex = fallbackTex;
      }
      if (immediate && shader)
      {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        shader->Use();
        shader->SetInt("texture0", 0);
        shader->SetMat4("mvp_matrix", mvp);
        CreatureMeshGpuCache::Instance().DrawLegacyEquipment(prim.mesh);
      }
      else if (queue)
      {
        CreatureDrawRequest req;
        req.Kind = CreatureDrawKind::SkeletalMesh;
        req.Mvp = mvp;
        req.Texture = tex;
        req.SkeletalMesh = {asset, &prim.mesh};
        if (legacy && attachment < legacy->Attachments.size())
        {
          const size_t primitive = static_cast<size_t>(&prim - asset->primitives.data());
          if (primitive < legacy->kSourcePrimitiveCount)
          {
            auto &witness = legacy->Primitives[attachment * legacy->kSourcePrimitiveCount + primitive];
            witness.Attachment = attachment;
            witness.SourcePrimitive = primitive;
            witness.QueueIndex = queue->Size();
            witness.TextureStem = &prim.textureStem;
            witness.FileTexture = fileTexture;
            witness.AliasedOwner = !req.SkeletalMesh.owner_before(asset) && !asset.owner_before(req.SkeletalMesh);
            witness.Issue.Mesh = req.SkeletalMesh.get();
            witness.Issue.SubmittedMvp = req.Mvp;
            witness.Issue.SubmittedTexture = req.Texture;
          }
        }
        queue->Push(std::move(req));
      }
    }
  }
}

std::shared_ptr<const LegacyItemPartsMesh>
CachedPartsMeshes(const std::string &itemId, const UItemDefinitionStorage *items)
{
  return EquipmentPartsAssets().Get(itemId, [&]()
  {
    auto slot = std::make_shared<LegacyItemPartsMesh>();
    slot->meshes = LoadPartsMeshes(itemId, items);
    if (slot->meshes.empty())
    {
      slot->meshes.push_back(BuildBoxMesh(glm::vec3(0.f, 0.18f, 0.f),
                                          glm::vec3(0.07f, 0.38f, 0.07f)));
    }
    glm::vec3 minV(1e9f), maxV(-1e9f);
    for (const auto &mesh : slot->meshes)
    {
      for (size_t i = 0; i + 4 < mesh.interleavedPosUv.size(); i += 5)
      {
        const glm::vec3 p(mesh.interleavedPosUv[i], mesh.interleavedPosUv[i + 1],
                          mesh.interleavedPosUv[i + 2]);
        minV = glm::min(minV, p);
        maxV = glm::max(maxV, p);
      }
    }
    if (minV.x <= maxV.x)
    {
      const glm::vec3 center = (minV + maxV) * 0.5f;
      const glm::vec3 ext = maxV - minV;
      const float maxExtent = std::max(1e-5f, std::max(ext.x, std::max(ext.y, ext.z)));
      const float scale = 0.7f / maxExtent;
      slot->fit = glm::scale(glm::mat4(1.f), glm::vec3(scale)) *
                  glm::translate(glm::mat4(1.f), -center);
    }
    return slot;
  });
}

struct WieldGripLocal
{
  bool enabled{false};
  glm::mat4 rotation{1.f}, fit{1.f};
};

EquipmentMetadata<std::shared_ptr<WieldGripLocal>> gripFits;

const WieldGripLocal &CachedWieldGrip(const std::string &itemId,
                                      const CreatureGltfMeshAsset &asset)
{
  const std::lock_guard lock(gripFits.mutex);
  auto &cache = gripFits.Current();
  if (const auto found = cache.find(itemId); found != cache.end())
    return *found->second;
  auto entry = std::make_shared<WieldGripLocal>();
  std::string text;
  auto *paths = IUPlatformPaths::TryGet();
  if (paths &&
      paths->ReadAssetText("models/items/" + itemId + "/wield_grip.json", text))
  {
    try
    {
      const auto json = nlohmann::json::parse(text);
      if (json.value("fit", std::string()) == "authored_origin")
      {
        const auto origin = json.at("origin");
        const auto euler = json.at("euler_deg");
        const glm::vec3 gripOrigin(origin.at(0).get<float>(),
                                   origin.at(1).get<float>(),
                                   origin.at(2).get<float>());
        WearLocal orientation;
        orientation.eulerDeg =
            glm::vec3(euler.at(0).get<float>(), euler.at(1).get<float>(),
                      euler.at(2).get<float>());
        entry->rotation = WearLocalMatrix(orientation);
        glm::vec3 low(1e9f), high(-1e9f);
        for (const auto &primitive : asset.primitives)
          for (size_t i = 0; i + 4 < primitive.mesh.interleavedPosUv.size();
               i += 5)
          {
            const auto &v = primitive.mesh.interleavedPosUv;
            const glm::vec3 p(v[i], v[i + 1], v[i + 2]);
            low = glm::min(low, p);
            high = glm::max(high, p);
          }
        const glm::vec3 size = high - low;
        const float span = std::max({size.x, size.y, size.z});
        if (span > 1e-5f)
        {
          entry->fit = glm::scale(glm::mat4(1.f), glm::vec3(.7f / span)) *
                       glm::translate(glm::mat4(1.f), -gripOrigin);
          entry->enabled = true;
        }
      }
    }
    catch (const std::exception &error)
    {
      std::cerr << "Invalid wield grip " << itemId << ": " << error.what()
                << '\n';
    }
  }
  cache[itemId] = entry;
  return *entry;
}

void SubmitItemOnSingleBone(CreatureDrawQueue *queue, UShaderProgram *shader,
                            const std::string &itemId,
                            const std::string &boneName, float extraScale,
                            const float offset[3], const float euler[3],
                            const glm::mat4 &viewProj, const glm::mat4 &bodyMat,
                            BoneMatrixLookupView bones, bool immediate,
                            BoneBoundsLookupView bounds,
                            const ItemVisualInputs &inputs,
                            const UItemDefinitionStorage *items)
{
  if (itemId.empty() || boneName.empty())
  {
    return;
  }
  WearLocal wear;
  wear.bones = {boneName};
  wear.offset = glm::vec3(offset[0], offset[1], offset[2]);
  wear.eulerDeg = glm::vec3(euler[0], euler[1], euler[2]);
  wear.scale = extraScale;
  glm::mat4 wearLocal = WearLocalMatrix(wear);
  const GLuint fallbackTex = SolidColorTex(itemId);

  glm::mat4 boneMat(1.f);
  if (!bones(boneName, boneMat))
  {
    return;
  }

  const auto surfacePath = ResolveGltfAbs(itemId, false, items);
  if (const auto surface = FindSurface(surfacePath))
  {
    glm::vec3 low, high, palm(0.f);
    if (bounds && bounds(boneName, low, high))
      palm = CreaturePalmGripPosition(low, high);
    const auto *definition = items ? items->Get(itemId) : nullptr;
    const float scale = definition ? definition->Visual.TpScale : 1.f;
    auto local =
        ItemWieldLocalMatrix(*surface, palm, boneName == "leftItem", scale);
    glm::mat4 head;
    if (boneName == "rightItem" && ItemHasSupportGrip(*surface) &&
        bones("head", head))
      local =
          glm::inverse(boneMat) *
          ItemBowModelMatrix(*surface, glm::vec3(boneMat * glm::vec4(palm, 1)),
                             head, scale);
    CreatureDrawQueue::SourceRange heldSurface(queue, DrawSource::Held, 1);
    QueueItemSurface(queue, surface, surfacePath, viewProj,
                     bodyMat * boneMat * local, false, inputs);
    return;
  }
  auto asset = LoadItemGltf(itemId, false, items);
  if (asset && !asset->primitives.empty())
  {
    glm::mat4 local;
    glm::vec3 low, high;
    const auto &grip = CachedWieldGrip(itemId, *asset);
    if (grip.enabled && bounds && bounds(boneName, low, high))
      local =
          glm::translate(glm::mat4(1.f), CreaturePalmGripPosition(low, high)) *
          wearLocal * grip.rotation * grip.fit;
    else
    {
      wear.offset.y += .05f;
      local = WearLocalMatrix(wear) * FitGltfToBone(*asset, .7f);
    }
    const std::filesystem::path gltfAbs = surfacePath;
    const glm::mat4 mvp = viewProj * bodyMat * boneMat * local;
    CreatureDrawQueue::SourceRange heldMeshes(queue, DrawSource::Held, asset->primitives.size());
    for (const GltfPrimitiveCpu &prim : asset->primitives)
    {
      if (prim.mesh.interleavedPosUv.empty() || prim.mesh.indices.empty())
      {
        continue;
      }
      GLuint tex = 0;
      if (!gltfAbs.empty())
      {
        tex = ItemGltfTextureCache::Instance().Get(gltfAbs, prim.textureStem);
      }
      if (tex == 0)
      {
        tex = fallbackTex;
      }
      DrawMeshImmediateOrQueue(queue, shader, mvp, tex, prim.mesh, immediate,
                               asset);
    }
    return;
  }

  // A queued draw can outlive the cache generation that supplied its mesh.
  const auto partsFit = CachedPartsMeshes(itemId, items);
  wear.offset.y += .05f;
  wearLocal = WearLocalMatrix(wear);
  const glm::mat4 mvp = viewProj * bodyMat * boneMat * wearLocal * partsFit->fit;
  CreatureDrawQueue::SourceRange heldParts(queue, DrawSource::Held, partsFit->meshes.size());
  for (const auto &mesh : partsFit->meshes)
  {
    DrawMeshImmediateOrQueue(queue, shader, mvp, fallbackTex, mesh, immediate,
                             partsFit);
  }
}

void ResolveWieldParams(const UItemDefinitionStorage *items,
                        const std::string &itemId, float &scale,
                        float offset[3], float euler[3])
{
  scale = 1.25f;
  offset[0] = offset[1] = offset[2] = 0.f;
  euler[0] = euler[1] = euler[2] = 0.f;
  if (!items || itemId.empty())
  {
    return;
  }
  if (const ItemDefinition *def = items->Get(itemId))
  {
    scale = DefaultWieldScale(*def) * def->Visual.TpScale;
    std::string fitAxis;
    ResolveWieldPose(*def, offset, euler, fitAxis);
    (void)fitAxis;
  }
}

} // namespace

void WornEquipmentDrawer::InspectVisualAssets(VisualAssetCensus &census)
{
  const auto path = [](StlSourceStorage &out, const std::string &value) { out.Text(value); };
  wornPaths.Inspect(census, 0, path);
  resolvedPaths.Inspect(census, 1, path);
  wearFits.Inspect(census, 2, [](StlSourceStorage &out, const auto &fit) {
    out.SharedObject<WornItemLocal>();
    out.VectorBacking(fit->wear.bones);
    for (const auto &bone : fit->wear.bones)
      out.Text(bone);
  });
  gripFits.Inspect(census, 3, [](StlSourceStorage &out, const auto &) {
    out.SharedObject<WieldGripLocal>();
  });
  SharedLegacyGltfAssets().Inspect(census, VisualAssetOwner::Equipment);
  EquipmentPartsAssets().Inspect(census, VisualAssetOwner::Equipment);
  const std::lock_guard lock(looseCubeMutex);
  census.Add(looseCubeOwner, VisualAssetOwner::Equipment);
}

bool WornEquipmentDrawer::SubmitLoose(CreatureDrawQueue &queue,
                                      const std::string &id,
                                      const glm::mat4 &vp,
                                      const glm::mat4 &model, glm::vec3 size,
                                      unsigned int blockTexture, bool onSupport,
                                      const ItemVisualInputs &inputs,
                                      uint64_t lightSampleInstance,
                                      const UItemDefinitionStorage *items)
{
  const auto surfacePath = ResolveGltfAbs(id, false, items);
  if (const auto surface = FindSurface(surfacePath))
  {
    CreatureDrawQueue::SourceRange loose(&queue, DrawSource::WorldItem, 1);
    QueueItemSurface(&queue, surface, surfacePath, vp,
                     model * ItemLooseLocalMatrix(*surface, size, onSupport),
                     true, inputs, {}, lightSampleInstance);
    return false;
  }
  if (auto asset = LoadItemGltf(id, false, items))
  {
    const auto &path = surfacePath;
    CreatureDrawQueue::SourceRange looseMeshes(&queue, DrawSource::WorldItem, asset->primitives.size());
    for (const auto &prim : asset->primitives)
    {
      auto tex = ItemGltfTextureCache::Instance().Get(path, prim.textureStem);
      if (!tex)
        tex = SolidColorTex(id);
      const auto world_model =
          model * FitGltfToBone(*asset, std::max({size.x, size.y, size.z}));
      DrawMeshImmediateOrQueue(&queue, nullptr, vp * world_model, tex,
                               prim.mesh, false, asset, &world_model);
    }
    return true;
  }
  else
  {
    const auto &cube = LooseCube();
    CreatureDrawQueue::SourceRange looseCube(&queue, DrawSource::WorldItem, 1);
    const auto world_model = model * glm::scale(glm::mat4(1), size);
    DrawMeshImmediateOrQueue(&queue, nullptr, vp * world_model,
                             blockTexture ? blockTexture : SolidColorTex(id),
                             cube->meshes.front(), false, cube, &world_model);
  }
  return false;
}

bool WornEquipmentDrawer::SubmitCarried(
    CreatureDrawQueue &queue, const std::string &id, const glm::mat4 &vp,
    const glm::mat4 &model, glm::vec3 size, glm::vec3 carrierRight,
    unsigned int blockTexture, const ItemVisualInputs &inputs,
    uint64_t lightSampleInstance, const UItemDefinitionStorage *items)
{
  const auto path = ResolveGltfAbs(id, false, items);
  if (const auto asset = FindSurface(path))
  {
    CreatureDrawQueue::SourceRange carried(&queue, DrawSource::WorldItem, 1);
    QueueItemSurface(&queue, asset, path, vp,
                     model * ItemCarryLocalMatrix(*asset, carrierRight), true,
                     inputs, {}, lightSampleInstance);
    return false;
  }
  return SubmitLoose(queue, id, vp, model, size, blockTexture, false, inputs,
                     lightSampleInstance, items);
}

bool WornEquipmentDrawer::CarriedContacts(const std::string &id,
                                          glm::vec3 carrierRight, float scale,
                                          int hands, glm::vec3 &right,
                                          glm::vec3 &left,
                                          const UItemDefinitionStorage *items)
{
  const auto asset = FindSurface(ResolveGltfAbs(id, false, items));
  if (!asset || !(asset->Grip.HasCarryRightGrip || asset->Grip.HasRightGrip) ||
      (hands == 2 && !asset->Grip.HasCarryLeftGrip))
    return false;
  const auto model = glm::scale(glm::mat4(1), glm::vec3(scale)) *
                     ItemCarryLocalMatrix(*asset, carrierRight);
  right = glm::vec3(model * glm::vec4(asset->Grip.HasCarryRightGrip
                                          ? asset->Grip.CarryRightGrip
                                          : asset->Grip.RightGrip,
                                      1));
  left = asset->Grip.HasCarryLeftGrip
             ? glm::vec3(model * glm::vec4(asset->Grip.CarryLeftGrip, 1))
             : right;
  return true;
}

bool WornEquipmentDrawer::LooseRightGrip(const std::string &id, glm::vec3 size,
                                         glm::vec3 &contact,
                                         const UItemDefinitionStorage *items)
{
  const auto surface = FindSurface(ResolveGltfAbs(id, false, items));
  if (!surface || !surface->Grip.HasRightGrip)
    return false;
  contact = glm::vec3(ItemLooseLocalMatrix(*surface, size, false) *
                      glm::vec4(surface->Grip.RightGrip, 1));
  return true;
}

void WornEquipmentDrawer::SubmitFromCreature(
    CreatureDrawQueue &queue, const UCreature &creature,
    const glm::mat4 &viewProj, const glm::mat4 &bodyMat,
    BoneMatrixLookupView bones, BoneBoundsLookupView bounds,
    const UItemDefinitionStorage *items, bool allowHeadCosmetic,
    bool allowBackCosmetic)
{
  std::array<WornArmorPreviewSlot, UCreatureInventory::kArmorSlotCount> slots{};
  for (size_t i = 0; i < UCreatureInventory::kArmorSlotCount; ++i)
  {
    const InventoryEntryRef &e = creature.GetInventory().GetEquippedArmor(i);
    if (!e.empty && !e.broken && e.kind == InventoryEntryKind::Item)
    {
      slots[i].ItemId = e.Id;
    }
  }
  const bool isHumanoid =
      creature.GetTypeId() == "human" || creature.GetTypeId() == "bot";
  if (isHumanoid)
  {
    const auto &look = creature.GetHumanAppearance();
    if (allowHeadCosmetic && slots[0].ItemId.empty() &&
        !look.headwearAccessoryId.empty() && look.headwearAccessoryId != "none")
    {
      slots[0].ItemId = "acc:" + look.headwearAccessoryId;
    }
    if (allowBackCosmetic && slots[1].ItemId.empty() &&
        !look.backAccessoryId.empty() && look.backAccessoryId != "none")
    {
      slots[1].ItemId = "acc:" + look.backAccessoryId;
    }
  }
  for (size_t i = 0; i < slots.size(); ++i)
  {
    auto *audit = UNaturalWornBodyFieldAuditScope::Current;
    const bool selected = audit && i == 0 && audit->Actor == creature.GetId() &&
        slots[i].ItemId == (audit->LegacyProfile ? "qa_legacy_leather_head" : "leather_head") &&
        audit->ArmorInstance == creature.GetInventory().GetEquippedArmor(i).instanceId;
    auto *legacy = selected && audit->LegacyProfile ? &audit->LegacyWorn : nullptr;
    const auto first = selected ? queue.Size() : 0;
    SubmitItemOnBones(&queue, nullptr, slots[i].ItemId, i, viewProj, bodyMat,
                      bones, false, bounds, items, legacy);
    if (legacy)
    {
      audit->WornRangeFirst = first;
      audit->WornRangeEnd = queue.Size();
      continue;
    }
    if (!selected || queue.Size() != first + 1)
      continue;
    const auto &draw = queue.InspectRequests()[first];
    if (draw.Kind != CreatureDrawKind::ItemSurface || !draw.ItemSurface)
      continue;
    auto &worn = audit->Worn;
    ++worn.Admissions;
    audit->WornRangeFirst = first;
    audit->WornRangeEnd = queue.Size();
    worn.Request = draw.ItemSurface.get();
    worn.Path = worn.Request->Path;
    worn.ViewProjection = viewProj;
    worn.SubmittedMvp = draw.Mvp;
    worn.OwnSamplePositionPresent = worn.Request->LightSamplePosition.has_value();
    glm::mat4 hatPose(1.f);
    worn.HatPrepared = bones("hat", hatPose) && bounds &&
        bounds("hat", worn.HatLow, worn.HatHigh);
    if (worn.HatPrepared)
      worn.HatWorld = bodyMat * hatPose;
  }
}

void WornEquipmentDrawer::SubmitWieldedFromCreature(
    CreatureDrawQueue &queue, const UCreature &creature,
    const UItemDefinitionStorage *items, const glm::mat4 &viewProj,
    const glm::mat4 &bodyMat, BoneMatrixLookupView bones,
    BoneBoundsLookupView bounds, bool hidePossessedWield)
{
  if (creature.CarryHandCount > 0 ||
      (hidePossessedWield && creature.IsPossessed()))
  {
    return;
  }
  const InventoryEntryRef *active = creature.GetInventory().GetActiveEntryRef();
  const InventoryEntryRef &off = creature.GetInventory().GetEquippedOffhand();
  std::string mainId;
  std::string offId;
  if (active && !active->empty && !active->broken &&
      active->kind == InventoryEntryKind::Item)
  {
    mainId = active->Id;
  }
  if (!off.empty && !off.broken && off.kind == InventoryEntryKind::Item)
  {
    offId = off.Id;
  }
  if (creature.HumanMotion.BowPresentationWeight > .001f)
    offId.clear();

  auto *heldAudit = UHeldLegacyCarrierDrawAuditScope::Current;
  if (heldAudit && (heldAudit->Actor != creature.GetId() || !active ||
                    active->instanceId != heldAudit->ExpectedInstance ||
                    mainId != "raw_meat" || !offId.empty()))
    heldAudit = nullptr;
  const auto heldFirst = heldAudit ? queue.Size() : 0;
  SubmitWieldedPreview(
      &queue, nullptr, mainId, offId, items, viewProj, bodyMat, bones, false,
      bounds,
      MakeItemVisualInputs(active, creature.BowCharge,
                           creature.ActiveItemUsePhase(),
                           creature.GetInventory().IsCreative() ||
                               creature.GetInventory().Count(
                                   InventoryEntryKind::Item, "arrow") > 0),
      MakeItemVisualInputs(&off));
  if (heldAudit)
  {
    ++heldAudit->Submissions;
    heldAudit->ItemInstance = active->instanceId;
    heldAudit->HeldRangeFirst = heldFirst;
    heldAudit->HeldRangeEnd = queue.Size();
    heldAudit->ModelPath = ResolveGltfAbs(mainId, false, items);
    if (heldAudit->HeldRangeEnd - heldFirst == heldAudit->Primitives.size())
    {
      for (size_t i = 0; i < heldAudit->Primitives.size(); ++i)
      {
        const auto &request = queue.InspectRequests()[heldFirst + i];
        if (request.Kind != CreatureDrawKind::SkeletalMesh)
          continue;
        auto &issue = heldAudit->Primitives[i];
        issue.Mesh = request.SkeletalMesh.get();
        issue.SubmittedMvp = request.Mvp;
        issue.SubmittedTexture = request.Texture;
      }
    }
  }
}

void WornEquipmentDrawer::SubmitWieldedPreview(
    CreatureDrawQueue *queue, UShaderProgram *shader,
    const std::string &mainItemId, const std::string &offhandItemId,
    const UItemDefinitionStorage *items, const glm::mat4 &viewProj,
    const glm::mat4 &bodyMat, BoneMatrixLookupView bones, bool immediate,
    BoneBoundsLookupView bounds, const ItemVisualInputs &mainInputs,
    const ItemVisualInputs &offInputs)
{
  float scale = 1.25f;
  float offset[3] = {0, 0, 0};
  float euler[3] = {0, 0, 0};
  if (!mainItemId.empty())
  {
    ResolveWieldParams(items, mainItemId, scale, offset, euler);
    SubmitItemOnSingleBone(queue, shader, mainItemId, "rightItem", scale,
                           offset, euler, viewProj, bodyMat, bones, immediate,
                           bounds, mainInputs, items);
  }
  const auto *mainDefinition = items ? items->Get(mainItemId) : nullptr;
  const bool drawingBow = mainDefinition && mainDefinition->Ranged.Enabled &&
                          mainInputs.BowCharge > 0;
  if (!offhandItemId.empty() && !drawingBow)
  {
    ResolveWieldParams(items, offhandItemId, scale, offset, euler);
    SubmitItemOnSingleBone(queue, shader, offhandItemId, "leftItem", scale,
                           offset, euler, viewProj, bodyMat, bones, immediate,
                           bounds, offInputs, items);
  }
}

void WornEquipmentDrawer::SubmitPreview(
    CreatureDrawQueue &queue,
    const std::array<WornArmorPreviewSlot, kWornArmorSlotCount> &slots,
    const glm::mat4 &viewProj, const glm::mat4 &bodyMat,
    BoneMatrixLookupView bones, BoneBoundsLookupView bounds,
    const UItemDefinitionStorage *items)
{
  for (size_t i = 0; i < slots.size(); ++i)
  {
    SubmitItemOnBones(&queue, nullptr, slots[i].ItemId, i, viewProj, bodyMat,
                      bones, false, bounds, items);
  }
}

} // namespace cutum
