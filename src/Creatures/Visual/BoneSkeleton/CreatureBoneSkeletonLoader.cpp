#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.h"
#include "Core/Memory/VisualDecodePermit.h"
#include "Diagnostics/MemoryAccounting/VisualLoaderSource.h"

#include "Creatures/Visual/BoneSkeleton/BoneSkeletonModelSpace.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace
{

constexpr float kBoneSkeletonUnitsPerBlock = 16.f;

glm::vec3 ReadSkeletalVec3Blocks(const nlohmann::json &object, const char *key,
                                 const glm::vec3 &fallback)
{
  const auto arr = object.find(key);
  if (arr == object.end() || !arr->is_array() || arr->size() < 3)
    return fallback;
  return BoneSkeletonUnitsToBlocks(glm::vec3((*arr)[0].get<float>(),
      (*arr)[1].get<float>(), (*arr)[2].get<float>()));
}

glm::ivec2 ReadUvPixels(const nlohmann::json &arr)
{
  if (!arr.is_array() || arr.size() < 2)
  {
    return {0, 0};
  }
  return {static_cast<int>(std::lround(arr[0].get<float>())),
          static_cast<int>(std::lround(arr[1].get<float>()))};
}

BoneSkeletonCubeDef ReadCube(const nlohmann::json &cubeJson, bool boneMirror)
{
  BoneSkeletonCubeDef cube;
  cube.originBlocks =
      ReadSkeletalVec3Blocks(cubeJson, "origin", cube.originBlocks);
  if (cubeJson.contains("size") && cubeJson["size"].is_array() &&
      cubeJson["size"].size() >= 3)
  {
    const auto &sz = cubeJson["size"];
    cube.sizeBlocks = BoneSkeletonUnitsToBlocks(
        glm::vec3(std::abs(sz[0].get<float>()), std::abs(sz[1].get<float>()),
                  std::abs(sz[2].get<float>())));
  }
  if (cubeJson.contains("pivot"))
  {
    cube.pivotBlocks =
        ReadSkeletalVec3Blocks(cubeJson, "pivot", cube.pivotBlocks);
    cube.hasPivot = true;
  }
  if (const auto uv = cubeJson.find("uv"); uv != cubeJson.end())
    cube.uvPixels = ReadUvPixels(*uv);
  if (cubeJson.contains("rotation"))
  {
    const auto &rot = cubeJson["rotation"];
    if (rot.is_array() && rot.size() >= 3)
    {
      cube.rotationDeg = glm::vec3(rot[0].get<float>(), rot[1].get<float>(),
                                   rot[2].get<float>());
    }
  }
  cube.inflateBlocks =
      cubeJson.value("inflate", 0.f) / kBoneSkeletonUnitsPerBlock;
  cube.mirror = cubeJson.value("mirror", boneMirror);
  return cube;
}

BoneSkeletonBoneDef ReadBone(const nlohmann::json &boneJson)
{
  BoneSkeletonBoneDef bone;
  bone.name = boneJson.value("name", "");
  bone.parent = boneJson.value("parent", "");
  bone.pivotBlocks =
      ReadSkeletalVec3Blocks(boneJson, "pivot", bone.pivotBlocks);
  if (boneJson.contains("bind_pose_rotation"))
  {
    const auto &rot = boneJson["bind_pose_rotation"];
    if (rot.is_array() && rot.size() >= 3)
    {
      bone.bindPoseRotationDeg =
          glm::vec3(rot[0].get<float>(), rot[1].get<float>(), rot[2].get<float>());
    }
  }
  bone.mirror = boneJson.value("mirror", false);
  if (boneJson.value("neverRender", false))
  {
    return bone;
  }
  if (boneJson.contains("rotation"))
  {
    const auto &rot = boneJson["rotation"];
    if (rot.is_array() && rot.size() >= 3)
    {
      bone.boneRotationDeg +=
          glm::vec3(rot[0].get<float>(), rot[1].get<float>(), rot[2].get<float>());
    }
  }
  if (const auto cubes = boneJson.find("cubes"); cubes != boneJson.end() && cubes->is_array())
  {
    bone.cubes.reserve(std::count_if(cubes->begin(), cubes->end(),
                                     [](const auto &entry) { return entry.is_object(); }));
    for (const auto &cubeJson : *cubes)
      if (cubeJson.is_object())
        bone.cubes.push_back(ReadCube(cubeJson, bone.mirror));
  }
  return bone;
}

void FinalizeBoneIndices(CreatureBoneSkeletonGeometry &geometry)
{
  geometry.boneIndexByName.clear();
  for (size_t i = 0; i < geometry.bones.size(); ++i)
  {
    geometry.boneIndexByName[geometry.bones[i].name] = i;
  }
}

void ReadBones(const nlohmann::json &bones, CreatureBoneSkeletonGeometry &out)
{
  out.bones.reserve(std::count_if(bones.begin(), bones.end(), [](const auto &entry)
  {
    const auto name = entry.find("name");
    return name != entry.end() && name->is_string() &&
           !name->template get_ref<const std::string &>().empty();
  }));
  for (const auto &entry : bones)
  {
    if (!entry.is_object())
      continue;
    auto bone = ReadBone(entry);
    if (!bone.name.empty())
      out.bones.push_back(std::move(bone));
  }
  FinalizeBoneIndices(out);
}

bool ParseGeometryObject(const nlohmann::json &geoObj,
                         CreatureBoneSkeletonGeometry &out)
{
  if (!geoObj.is_object())
  {
    return false;
  }
  out.humanRigVersion = geoObj.value("human_rig_version", 0);
  out.modelScale = out.humanRigVersion == 2 ? .9f : 1.f;
  out.textureSize.x = geoObj.value("texturewidth",
                                   geoObj.value("texture_width", 64));
  out.textureSize.y = geoObj.value("textureheight",
                                   geoObj.value("texture_height", 32));
  if (geoObj.contains("visible_bounds_offset"))
  {
    const auto &off = geoObj["visible_bounds_offset"];
    if (off.is_array() && off.size() >= 3)
    {
      out.visibleBoundsOffsetBlocks = BoneSkeletonVisibleBoundsOffsetBlocks(
          glm::vec3(off[0].get<float>(), off[1].get<float>(), off[2].get<float>()));
    }
  }
  out.visibleBoundsWidthBlocks =
      geoObj.value("visible_bounds_width", out.visibleBoundsWidthBlocks);
  out.visibleBoundsHeightBlocks =
      geoObj.value("visible_bounds_height", out.visibleBoundsHeightBlocks);

  if (!geoObj.contains("bones") || !geoObj["bones"].is_array())
  {
    return false;
  }
  ReadBones(geoObj["bones"], out);
  return !out.bones.empty();
}

} // namespace

std::optional<CreatureBoneSkeletonGeometry>
CreatureBoneSkeletonLoader::LoadFromFile(const std::string &path,
                                       const std::string &expectedId)
{
  const VisualDecodePermit permit;
  VisualLoaderSource source(VisualLoaderKind::Skeleton);
  try
  {
    const std::filesystem::path modelPath(path);
    auto document = source.ReadDocument(modelPath, CatalogJsonKind::Definitions, false);
    if (!document)
    {
      std::cerr << "CreatureBoneSkeletonLoader: cannot open " << path << std::endl;
      return std::nullopt;
    }
    auto &root = *document;

    CreatureBoneSkeletonGeometry geometry;

    if (root.contains("minecraft:geometry") && root["minecraft:geometry"].is_array())
    {
      for (const auto &entry : root["minecraft:geometry"])
      {
        if (!entry.is_object())
        {
          continue;
        }
        std::string id;
        if (entry.contains("description") && entry["description"].is_object())
        {
          id = entry["description"].value("identifier", "");
          geometry.textureSize.x = static_cast<int>(std::lround(
              entry["description"].value("texture_width", geometry.textureSize.x)));
          geometry.textureSize.y = static_cast<int>(std::lround(
              entry["description"].value("texture_height", geometry.textureSize.y)));
          if (entry["description"].contains("visible_bounds_offset"))
          {
            const auto &off = entry["description"]["visible_bounds_offset"];
            if (off.is_array() && off.size() >= 3)
            {
              geometry.visibleBoundsOffsetBlocks = BoneSkeletonVisibleBoundsOffsetBlocks(
                  glm::vec3(off[0].get<float>(), off[1].get<float>(),
                            off[2].get<float>()));
            }
          }
          geometry.visibleBoundsWidthBlocks =
              entry["description"].value("visible_bounds_width",
                                       geometry.visibleBoundsWidthBlocks);
          geometry.visibleBoundsHeightBlocks =
              entry["description"].value("visible_bounds_height",
                                       geometry.visibleBoundsHeightBlocks);
        }
        if (!expectedId.empty() && !id.empty() && id != expectedId)
        {
          continue;
        }
        geometry.identifier = id;
        CreatureBoneSkeletonGeometry parsed;
        parsed.identifier = id;
        parsed.textureSize = geometry.textureSize;
        parsed.visibleBoundsOffsetBlocks = geometry.visibleBoundsOffsetBlocks;
        parsed.visibleBoundsWidthBlocks = geometry.visibleBoundsWidthBlocks;
        parsed.visibleBoundsHeightBlocks = geometry.visibleBoundsHeightBlocks;
        if (entry.contains("bones") && entry["bones"].is_array())
        {
          ReadBones(entry["bones"], parsed);
          if (!parsed.bones.empty())
          {
            source.Success();
            return parsed;
          }
        }
      }
    }

    for (const auto &[key, value] : root.items())
    {
      if (key.rfind("geometry.", 0) != 0 || !value.is_object())
      {
        continue;
      }
      if (!expectedId.empty() && key != expectedId)
      {
        continue;
      }
      CreatureBoneSkeletonGeometry parsed;
      parsed.identifier = key;
      if (ParseGeometryObject(value, parsed))
      {
        parsed.identifier = key;
        source.Success();
        return parsed;
      }
    }

    std::cerr << "CreatureBoneSkeletonLoader: no geometry in " << path << std::endl;
    return std::nullopt;
  }
  catch (const std::exception &e)
  {
    std::cerr << "CreatureBoneSkeletonLoader: " << path << ": " << e.what()
              << std::endl;
    return std::nullopt;
  }
}

} // namespace cutum
