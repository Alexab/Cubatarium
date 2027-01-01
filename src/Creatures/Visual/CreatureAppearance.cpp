#include "Creatures/Visual/CreatureAppearance.h"
#include "Core/Platform/IUPlatformPaths.h"
#include <filesystem>
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/HumanAtlasCompositor.h"

namespace cutum
{

namespace
{

std::string ResolvePartTextureKey(const std::string &speciesId,
                                  const std::string &stem,
                                  const ResolvedCreatureAppearance &appearance)
{
  if (const auto mapped = appearance.skinTextureOverrides.find(stem);
      mapped != appearance.skinTextureOverrides.end())
  {
    return mapped->second;
  }
  if (stem.empty())
  {
    return speciesId + "/body";
  }
  return speciesId + "/" + stem;
}

void AppendFallbackPart(const CreatureDefinition &def,
                        ResolvedCreatureAppearance &result)
{
  ResolvedCreaturePart part;
  part.partId = "body";
  part.offsetBlocks = glm::vec3(0.0f, def.bounds.restSizeBlocks.y * 0.5f, 0.0f);
  part.sizeBlocks = def.bounds.restSizeBlocks;
  const std::string stem = def.visual.defaultTextureKey.empty()
                               ? "body"
                               : def.visual.defaultTextureKey;
  part.baseTextureAssetKey = def.Id + "/" + stem;
  part.textureAssetKey = ResolvePartTextureKey(def.Id, stem, result);
  result.Parts.push_back(part);
}

void ResolvePartsFromSpecies(const CreatureDefinition &def,
                             ResolvedCreatureAppearance &result)
{
  const auto &parts = def.visual.GetParts();
  if (parts.empty())
  {
    AppendFallbackPart(def, result);
    return;
  }
  for (const CreatureVisualPartDef &partDef : parts)
  {
    ResolvedCreaturePart part;
    part.partId = partDef.Id;
    part.offsetBlocks = partDef.offsetBlocks;
    part.sizeBlocks = partDef.sizeBlocks;
    const std::string stem = partDef.textureStem.empty()
                                 ? def.visual.defaultTextureKey
                                 : partDef.textureStem;
    part.baseTextureAssetKey = def.Id + "/" + (stem.empty() ? "body" : stem);
    part.textureAssetKey = ResolvePartTextureKey(def.Id, stem, result);
    part.PivotBlocks = partDef.PivotBlocks;
    part.HasPivot = partDef.HasPivot;
    part.LimbKind = partDef.LimbKind;
    part.LimbAxis = partDef.LimbAxis;
    result.Parts.push_back(part);
  }
}

} // namespace

const SkinDefinition *FindCreatureVisualSkin(const USkinDefinitionStorage *skins,
    const std::string &speciesId, const std::string &skinId)
{
  const auto *skin = skins && !skinId.empty() ? skins->Get(skinId) : nullptr;
  if (!skin)
  {
    return nullptr;
  }
  const bool compatible =
      skin->creatureId.empty() || skin->creatureId == speciesId ||
      (skin->creatureId == "human" && speciesId == "bot");
  return compatible ? skin : nullptr;
}

ResolvedCreatureAppearance
ResolveCreatureAppearance(const UCreatureDefinitionStorage &species,
                          const USkinDefinitionStorage &skins,
                          const std::string &speciesId,
                          const std::string &skinId, const HumanAppearance &human)
{
  ResolvedCreatureAppearance result;
  const CreatureDefinition *def = species.Get(speciesId);
  if (!def)
  {
    result.useWireframeFallback = true;
    return result;
  }
  result.wireframeColor = def->visual.wireframeColor;
  result.visualBackend = def->visual.backend;
  result.textureLayout = def->visual.textureLayout;
  result.defaultTextureKey = def->visual.defaultTextureKey.empty()
                                 ? "body"
                                 : def->visual.defaultTextureKey;

  const auto *skin = FindCreatureVisualSkin(&skins, speciesId, skinId);
  if (skin)
  {
    result.effectiveSkinId = skinId;
    result.wireframeColor = skin->wireframeTint;
    const std::string prefix = "skin/" + skinId + "/";
    for (const auto &mapped : skin->textureMap)
      result.skinTextureOverrides[mapped.first] = prefix + mapped.second;
    if (!skin->textureKey.empty())
    {
      result.skinTextureOverrides.emplace(skin->textureKey, prefix + skin->textureKey);
      result.skinTextureOverrides.emplace("", prefix + skin->textureKey);
    }
    // Bundled B skins have one whole-mesh diffuse atlas as well as the
    // legacy rigid-part files. Explicit diffuse mappings take precedence.
    // Do not spread this atlas over unrelated glTF/rigid materials.
    if (ParseCreatureVisualBackend(def->visual.backend) == CreatureVisualBackend::BoneSkeleton)
      result.skinTextureOverrides.emplace("diffuse", prefix + "diffuse");
  }

  if (ParseCreatureVisualBackend(def->visual.backend) ==
      CreatureVisualBackend::RigidVoxels)
  {
    ResolvePartsFromSpecies(*def, result);
  }
  const bool usesHumanRig = (speciesId == "human" || speciesId == "bot");
  if (usesHumanRig && def->visual.humanAppearanceEnabled &&
      (!skin || skin->humanAppearanceEnabled))
  {
    auto look = human;
    look.Normalize();
    result.appearanceKey = look.Key();
    const CreatureDefinition *humanDef =
        speciesId == "human" ? def : species.Get("human");
    const std::string &rigDir =
        (humanDef && !humanDef->visual.sourceDirectory.empty())
            ? humanDef->visual.sourceDirectory
            : def->visual.sourceDirectory;
    const auto rigRoot = std::filesystem::path(rigDir);
    std::string geometry =
        "appearance/" + look.bodyVariant + "_" + look.hairstyleId + ".geo.json";
    if (!std::filesystem::is_regular_file(rigRoot / geometry))
    {
      // Custom pack with only the original 6 hairstyles falls back to short.
      const std::string fallbackGeo =
          "appearance/" + look.bodyVariant + "_short.geo.json";
      if (std::filesystem::is_regular_file(rigRoot / fallbackGeo))
        geometry = fallbackGeo;
    }

    auto layersRoot = rigRoot / "layers";
    if (!UHumanAtlasCompositor::HasModularLayers(layersRoot))
    {
      if (const auto *paths = IUPlatformPaths::TryGet())
      {
        const auto fallbackLayers =
            paths->AssetRoot() / "models/creatures/human/layers";
        if (UHumanAtlasCompositor::HasModularLayers(fallbackLayers))
          layersRoot = fallbackLayers;
      }
    }
    const bool useModular = !look.IsLegacyPrebakedTexture() &&
                            std::filesystem::is_regular_file(rigRoot / geometry) &&
                            UHumanAtlasCompositor::HasModularLayers(layersRoot);
    if (useModular)
    {
      result.geometryFileOverride = geometry;
      if (speciesId != "human" && !rigDir.empty())
      {
        result.geometrySourceDirectoryOverride = rigDir;
      }
      result.modularLayersRoot = layersRoot.generic_string();
      result.modularCompositeKey =
          look.TextureCompositeKey(result.effectiveSkinId);
      result.modularHumanAppearance = look;
      result.hasModularHumanAppearance = true;
      result.skinTextureOverrides["diffuse"] =
          "composited/human/" + result.modularCompositeKey;
    }
    else
    {
      const std::string fallbackColor =
          HumanAppearance::IsValidOption(HumanAppearance::LegacyColors,
                                         look.hairColorId)
              ? look.hairColorId
              : std::string("chestnut");
      const std::string stem =
          "appearance_" + look.bodyVariant + "_" + fallbackColor;
      const auto textureRoot =
          skin ? rigRoot.parent_path().parent_path() / "skins" /
                     result.effectiveSkinId
               : rigRoot;
      // Custom packs without the new matched geometry/atlas pair retain their
      // base appearance.
      if (std::filesystem::is_regular_file(rigRoot / geometry) &&
          std::filesystem::is_regular_file(textureRoot / "textures" /
                                           (stem + ".png")))
      {
        result.geometryFileOverride = geometry;
        if (speciesId != "human" && !rigDir.empty())
        {
          result.geometrySourceDirectoryOverride = rigDir;
        }
        result.skinTextureOverrides["diffuse"] =
            skin ? "skin/" + result.effectiveSkinId + "/" + stem
                 : "human/" + stem;
      }
    }
  }
  return result;
}

} // namespace cutum
