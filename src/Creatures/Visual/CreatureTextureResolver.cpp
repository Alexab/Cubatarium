#include "Creatures/Visual/CreatureTextureResolver.h"

#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include <iostream>
#include <mutex>
#include <unordered_set>

namespace cutum
{

namespace
{

std::mutex gMissingCreatureTextureLoggedMutex;
std::unordered_set<std::string> gMissingCreatureTextureLogged;

} // namespace

GLuint ResolveCreatureSpeciesTexture(const UCreatureTextureStorage &textures,
                                     const std::string &speciesId,
                                     const std::string &stem,
                                     const std::string &defaultStem,
                                     const ResolvedCreatureAppearance *appearance)
{
  if (appearance)
  {
    const auto mapped = appearance->skinTextureOverrides.find(stem);
    if (mapped != appearance->skinTextureOverrides.end())
    {
      if (appearance->hasModularHumanAppearance &&
          !appearance->modularCompositeKey.empty() &&
          !appearance->modularLayersRoot.empty() &&
          mapped->second.rfind("composited/human/", 0) == 0)
      {
        if (const GLuint composed = textures.GetOrCreateCompositedTexture(
                appearance->modularCompositeKey, appearance->modularLayersRoot,
                appearance->modularHumanAppearance,
                appearance->effectiveSkinId))
        {
          return composed;
        }
      }
      if (const GLuint tex = textures.GetTexture(mapped->second))
        return tex;
    }
  }
  const std::string keys[] = {
      speciesId + "/" + stem,
      speciesId + "/diffuse",
      speciesId + "/" + defaultStem,
      speciesId + "/body",
  };
  for (const std::string &key : keys)
  {
    if (!key.empty() && key.back() != '/')
    {
      if (const GLuint tex = textures.GetTexture(key))
      {
        return tex;
      }
    }
  }
  return 0;
}

GLuint ResolveCreaturePartTexture(const UCreatureTextureStorage &textures,
                                 const ResolvedCreaturePart &part)
{
  if (const GLuint tex = textures.GetTexture(part.textureAssetKey))
    return tex;
  return part.baseTextureAssetKey.empty() ? 0 : textures.GetTexture(part.baseTextureAssetKey);
}

bool LogCreatureMissingTextureOnce(const std::string &logKey,
                                   const std::string &message)
{
  {
    const std::lock_guard<std::mutex> lock(gMissingCreatureTextureLoggedMutex);
    if (!gMissingCreatureTextureLogged.insert(logKey).second)
    {
      return false;
    }
  }
  std::cerr << message << std::endl;
  return true;
}

} // namespace cutum
