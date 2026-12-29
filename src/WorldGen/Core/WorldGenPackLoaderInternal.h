#pragma once

#include "WorldGen/Core/WorldGenPack.h"
#include <filesystem>
#include <string>
#include <vector>

namespace cutum
{

struct PackRegistryRetainedSource;

std::vector<BiomeKey> BuiltinWorldGenBiomeKeys();
bool IsValidWorldGenBiomeKey(const std::string &key);
void LoadWorldGenPackSubDocuments(const std::filesystem::path &root,
                                  WorldGenPack &pack,
                                  PackRegistryRetainedSource *source);

} // namespace cutum
