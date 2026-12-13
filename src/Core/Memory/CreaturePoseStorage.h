#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonTypes.h"

namespace cutum
{
inline void MeasureSkeletonGeometry(const CreatureBoneSkeletonGeometry &geometry, StlSourceStorage &out) noexcept
{
  out.Text(geometry.identifier);
  out.VectorBacking(geometry.bones);
  for (const auto &bone : geometry.bones)
  {
    out.Text(bone.name);
    out.Text(bone.parent);
    out.VectorBacking(bone.cubes);
  }
  out.Hash(geometry.boneIndexByName);
  for (const auto &bone : geometry.boneIndexByName)
    out.Text(bone.first);
}

// Value backing only. Count shared appearance objects at their owner separately.
inline void MeasureAppearanceBacking(const ResolvedCreatureAppearance &a, StlSourceStorage &s) noexcept
{
  s.Text(a.effectiveSkinId);
  s.Text(a.geometryFileOverride);
  s.Text(a.appearanceKey);
  s.Text(a.visualBackend);
  s.Text(a.textureLayout);
  s.Text(a.defaultTextureKey);
  s.Hash(a.skinTextureOverrides);
  for (const auto &[key, value] : a.skinTextureOverrides)
  {
    s.Text(key);
    s.Text(value);
  }
  s.VectorBacking(a.Parts);
  for (const auto &part : a.Parts)
  {
    s.Text(part.partId);
    s.Text(part.textureAssetKey);
    s.Text(part.baseTextureAssetKey);
    s.Text(part.LimbKind);
    s.Text(part.LimbAxis);
  }
}

inline void MeasurePoseBacking(const BoneSkeletonPose &pose, StlSourceStorage &s) noexcept
{
  s.Hash(pose.bones);
  for (const auto &bone : pose.bones)
    s.Text(bone.first);
}
}
