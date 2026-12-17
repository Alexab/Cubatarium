#ifndef TEXTUREOVERRIDES_H
#define TEXTUREOVERRIDES_H

#include <filesystem>
#include <iosfwd>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct TextureFaceOverride
{
  std::vector<int> Faces;
  std::string Stem;
};

using TextureOverrideMap =
    std::unordered_map<std::string, std::vector<TextureFaceOverride>>;

struct TextureOverrideSourceReceipt;
struct TextureOverrideSourceObserver;
struct TextureOverrideLoadOperationConsumer;
TextureOverrideMap LoadTextureOverrides(const std::filesystem::path &packRoot,
    TextureOverrideSourceReceipt *source=nullptr,const TextureOverrideSourceObserver *observer=nullptr,
    const TextureOverrideLoadOperationConsumer *operation=nullptr);
TextureOverrideMap CompileTextureOverridesJson(const nlohmann::json &root);
// Existing supported YAML subset; same streaming/partial-result policy.
TextureOverrideMap ParseTextureOverridesYaml(std::istream &in);

} // namespace cutum

#endif
