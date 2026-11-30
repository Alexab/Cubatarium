#include "WorldGen/Core/CatalogJsonSource.h"
#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/ResourceBlockSource.h"
#include "WorldGen/Core/CatalogCandidateSourceEnvelope.h"
#include "ResourcePacks/TextureOverrides.h"
#include "Render/Textures/TextureBase.h"
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace fs = std::filesystem;
using json = nlohmann::json;

std::string PackQualifiedTextureStem(const std::string &packId,
                                     const std::string &stem)
{
  return packId + "/" + stem;
}

std::optional<ResourcePackManifest> CompileResourcePackManifest(const json &d,const fs::path &root)
{
  ResourcePackManifest m;
  m.Root = root;
  m.Id = d.value("id", root.filename().string());
  m.Name = d.value("name", m.Id);
  m.License = d.value("license", "");
  m.Version = d.value("version", 1);
  m.Priority = d.value("priority", 0);
  m.Resolution = d.value("resolution", 16);
  m.PackFormat = d.value("pack_format", 1);
  m.MinGameVersion = d.value("min_game_version", "");
  m.AllowResolutionMix = d.value("allow_resolution_mix", false);
  if (d.contains("depends") && d["depends"].is_array())
  {
    for (const auto &dep : d["depends"])
    {
      if (dep.is_string())
      {
        m.Depends.push_back(dep.get<std::string>());
      }
    }
  }
  if (d.contains("conflicts") && d["conflicts"].is_array())
  {
    for (const auto &c : d["conflicts"])
    {
      if (c.is_string())
      {
        m.Conflicts.push_back(c.get<std::string>());
      }
    }
  }
  const std::string role = d.value("worldgen_role", "secondary");
  m.Role =
      (role == "primary") ? WorldgenRole::Primary : WorldgenRole::Secondary;
  const std::string merge = d.value("merge_mode", "skip_existing");
  if (merge == "override")
  {
    m.MergeMode = PackMergeMode::Override;
  }
  else if (merge == "duplicate")
  {
    m.MergeMode = PackMergeMode::Duplicate;
  }
  else
  {
    m.MergeMode = PackMergeMode::SkipExisting;
  }
  return m;
}

std::optional<ResourcePackManifest>
UResourcePack::LoadManifest(const fs::path &root)
{
  const fs::path packJson = root / "pack.json";
  if (!fs::exists(packJson))
  {
    std::cerr << "UResourcePack: missing pack.json in " << root << std::endl;
    return std::nullopt;
  }
  std::ifstream in(packJson);
  if (!in.is_open())
  {
    return std::nullopt;
  }
  try
  {
    // The JSON lexer consumes UTF-8 BOM directly from the stream as well.
    const auto d = ParseAndCloseCatalogFileJson(in,CatalogJsonKind::Manifest);
    return CompileResourcePackManifest(d,root);
  }
  catch (const json::exception &e)
  {
    std::cerr << "UResourcePack: pack.json parse error " << root << ": "
              << e.what() << std::endl;
    return std::nullopt;
  }
}

void ResourceBlockSourceReceipt::Admit(const CatalogJsonSourceShape &source) noexcept
{
  bool candidateOverflow=source.overflow;
  size_t values=source.bytes;detail::CandidateAdd(values,1,candidateOverflow);
  const auto candidate=BoundCatalogCandidateSource(CatalogCandidateKind::Block,
      {values,source.bytes,candidateOverflow});
  supported=supported && source.success && source.kind==CatalogJsonKind::ResourceBlocks &&
      source.model_supported && candidate.supported;
  overflow=overflow || source.overflow || candidate.overflow;
  detail::CandidateAdd(files,1,overflow);
  detail::CandidateAdd(logical_bytes,source.bytes,overflow);
  detail::CandidateAdd(parser_source_sum,source.requested_heap_upper,overflow);
  detail::CandidateAdd(candidate_conversion_sum,candidate.requested_heap_upper,overflow);
  largest_input=std::max(largest_input,source.bytes);
}
void ResourceBlockSourceReceipt::Append(const ResourceBlockSourceReceipt &source) noexcept
{
  supported=supported && source.supported;overflow=overflow || source.overflow;
  detail::CandidateAdd(files,source.files,overflow);
  detail::CandidateAdd(logical_bytes,source.logical_bytes,overflow);
  detail::CandidateAdd(parser_source_sum,source.parser_source_sum,overflow);
  detail::CandidateAdd(candidate_conversion_sum,source.candidate_conversion_sum,overflow);
  largest_input=std::max(largest_input,source.largest_input);
  // Empty inspector aggregates begin true. Every actual owner must complete
  // with a supported nonoverflow input, including overflow caused by the sum.
  complete=complete && source.complete && supported && !overflow;
}

std::vector<ResourcePackBlock>
UResourcePack::LoadBlocks(const ResourcePackManifest &manifest,
    ResourceBlockSourceReceipt *source,const ResourceBlockSourceObserver *observer)
{
  ResourceBlockSourceReceipt local;
  auto &receipt=source?*source:local;
  std::vector<ResourcePackBlock> blocks;
  const fs::path blocksDir = manifest.Root / "blocks";
  if (!fs::exists(blocksDir))
  {
    return blocks;
  }
  for (const auto &entry : fs::directory_iterator(blocksDir))
  {
    if (entry.path().extension() != ".json")
    {
      continue;
    }
    std::ifstream file(entry.path());
    if (!file.is_open())
    {
      receipt.supported=false; // Unfed/read-refused leaf stays unknown.
      continue;
    }
    CatalogJsonSourceShape completed;
    try
    {
      const auto d = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::ResourceBlocks,true,&completed);
      // Same exact closed logical stream, BEFORE any BlockDefinition scratch,
      // strings/maps/defaults or aggregate Append/vector reallocation.
      receipt.Admit(completed);
      if(observer && observer->before_candidate)
        observer->before_candidate(observer->context,receipt,completed,!file.is_open());
      ParsedBlockJson parsed = ParseBlockFromJson(d, true);
      if (!parsed.Valid)
      {
        std::cerr << "UResourcePack: skip invalid block " << entry.path()
                  << std::endl;
        continue;
      }
      AppendResourcePackBlock(blocks,std::move(parsed));
    }
    catch (const json::exception &e)
    {
      if(!completed.success)receipt.supported=false;
      std::cerr << "UResourcePack: parse error " << entry.path() << ": "
                << e.what() << std::endl;
    }
  }
  return blocks;
}

void AppendResourcePackBlock(std::vector<ResourcePackBlock> &blocks,
    ParsedBlockJson &&parsed)
{
  blocks.push_back(AdoptParsedResourceBlock(std::move(parsed)));
}

ResourcePackBlock AdoptParsedResourceBlock(ParsedBlockJson &&parsed)
{
  ResourcePackBlock block;
  block.Definition = std::move(parsed.Definition);
  block.TextureStems = std::move(parsed.TextureStems);
  return block;
}

fs::path UResourcePack::TexturePath(const ResourcePackManifest &manifest,
                                    const std::string &stem)
{
  return manifest.Root / "textures" / "blocks" / (stem + ".png");
}

TextureOverrideMap
UResourcePack::LoadTextureOverrideMap(const ResourcePackManifest &manifest,
    TextureOverrideSourceReceipt *source,const TextureOverrideSourceObserver *observer)
{
  return LoadTextureOverrides(manifest.Root,source,observer);
}

void UResourcePack::RegisterTextures(const ResourcePackManifest &manifest,
                                     UTextureBaseStorage &storage)
{
  const fs::path texDir = manifest.Root / "textures" / "blocks";
  if (!fs::exists(texDir))
  {
    return;
  }
  for (const auto &entry : fs::directory_iterator(texDir))
  {
    if (entry.path().extension() == ".png")
    {
      const std::string stem = entry.path().stem().string();
      storage.Register(PackQualifiedTextureStem(manifest.Id, stem),
                       entry.path().string());
    }
  }
}

} // namespace cutum
