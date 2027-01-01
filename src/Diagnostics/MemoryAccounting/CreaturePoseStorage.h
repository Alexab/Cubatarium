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

inline void MeasureHumanAppearanceBacking(const HumanAppearance &h, StlSourceStorage &s) noexcept
{
  s.Text(h.bodyVariant);
  s.Text(h.hairstyleId);
  s.Text(h.hairColorId);
  s.Text(h.skinToneId);
  s.Text(h.eyeColorId);
  s.Text(h.faceStyleId);
  s.Text(h.facialHairId);
  s.Text(h.topId);
  s.Text(h.topPrimaryColor);
  s.Text(h.topAccentColor);
  s.Text(h.bottomId);
  s.Text(h.bottomColor);
  s.Text(h.footwearId);
  s.Text(h.footwearColor);
  s.Text(h.outerwearId);
  s.Text(h.outerwearColor);
  s.Text(h.headwearAccessoryId);
  s.Text(h.backAccessoryId);
}

// Value backing only. Count shared appearance objects at their owner separately.
inline void MeasureAppearanceBacking(const ResolvedCreatureAppearance &a, StlSourceStorage &s) noexcept
{
  s.Text(a.effectiveSkinId);
  s.Text(a.geometryFileOverride);
  s.Text(a.geometrySourceDirectoryOverride);
  s.Text(a.appearanceKey);
  s.Text(a.modularLayersRoot);
  s.Text(a.modularCompositeKey);
  MeasureHumanAppearanceBacking(a.modularHumanAppearance, s);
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
