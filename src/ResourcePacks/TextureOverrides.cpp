#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "ResourcePacks/TextureOverrides.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideSourceInput.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideLoadOperationSource.h"
#include <cctype>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace cutum
{

void TextureOverrideSourceReceipt::Append(const TextureOverrideSourceReceipt &source) noexcept
{
  supported=supported&&source.supported;overflow=overflow||source.overflow;
  detail::CandidateAdd(json_files,source.json_files,overflow);detail::CandidateAdd(yaml_files,source.yaml_files,overflow);
  detail::CandidateAdd(logical_bytes,source.logical_bytes,overflow);detail::CandidateAdd(parser_source_sum,source.parser_source_sum,overflow);
  detail::CandidateAdd(conversion_source_sum,source.conversion_source_sum,overflow);largest_input=std::max(largest_input,source.largest_input);
  complete=complete&&source.complete&&supported&&!overflow;
}
namespace
{

struct OverrideOperationContext
{
  TextureOverrideLoadOperationSource &operation;
  const TextureOverrideSourceObserver *observer;
  static void Before(void *ctx,const TextureOverrideSourceReceipt &source,bool json,size_t bytes,size_t lines,size_t commas,bool completed) noexcept
  {
    auto &self=*static_cast<OverrideOperationContext *>(ctx);
    self.operation.Published(source,json,bytes,lines,commas,completed);
    if(self.observer&&self.observer->before_allocation)
      self.observer->before_allocation(self.observer->context,source,json,bytes,lines,commas,completed);
  }
};

std::vector<int> FaceIndicesFromName(const std::string &face)
{
  if (face == "front")
  {
    return {0};
  }
  if (face == "right" || face == "east")
  {
    return {1};
  }
  if (face == "back" || face == "north")
  {
    return {2};
  }
  if (face == "left" || face == "west")
  {
    return {3};
  }
  if (face == "top")
  {
    return {4};
  }
  if (face == "bottom")
  {
    return {5};
  }
  if (face == "sides" || face == "side")
  {
    return {0, 1, 2, 3};
  }
  return {};
}

std::string Trim(const std::string &s)
{
  size_t start = 0;
  while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])))
  {
    ++start;
  }
  size_t end = s.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(s[end - 1])))
  {
    --end;
  }
  return s.substr(start, end - start);
}

void CommitOverrideEntry(std::vector<TextureFaceOverride> &overrides,
                         TextureFaceOverride &entry)
{
  if (entry.Faces.empty())
  {
    entry.Faces = {0, 1, 2, 3, 4, 5};
  }
  if (!entry.Stem.empty())
  {
    overrides.push_back(entry);
  }
  entry = TextureFaceOverride{};
}

void ParseFacesBracketList(const std::string &value,
                           TextureFaceOverride &entry)
{
  std::string inner = value;
  const auto lb = inner.find('[');
  const auto rb = inner.find(']');
  if (lb != std::string::npos && rb != std::string::npos && rb > lb)
  {
    inner = inner.substr(lb + 1, rb - lb - 1);
  }
  std::stringstream ss(inner);
  std::string token;
  while (std::getline(ss, token, ','))
  {
    token = Trim(token);
    const auto indices = FaceIndicesFromName(token);
    for (const int idx : indices)
    {
      entry.Faces.push_back(idx);
    }
  }
}

void ParseOverrideEntry(const nlohmann::json &entry,
                        std::vector<TextureFaceOverride> &out)
{
  if (!entry.is_object())
  {
    return;
  }
  TextureFaceOverride ov;
  if (entry.contains("stem") && entry["stem"].is_string())
  {
    ov.Stem = entry["stem"].get<std::string>();
  }
  if (entry.contains("faces") && entry["faces"].is_array())
  {
    for (const auto &f : entry["faces"])
    {
      if (!f.is_string())
      {
        continue;
      }
      const auto indices = FaceIndicesFromName(f.get<std::string>());
      for (const int idx : indices)
      {
        ov.Faces.push_back(idx);
      }
    }
  }
  CommitOverrideEntry(out, ov);
}

TextureOverrideMap LoadFromJson(const std::filesystem::path &path,
    TextureOverrideSourceReceipt &receipt,const TextureOverrideSourceObserver *observer,
    TextureOverrideLoadOperationSource *operation)
{
  detail::TextureOverrideFileSource source(receipt,true,observer);
  TextureOverrideMap result;
  std::ifstream in(path);
  if (!in.is_open())
  {
    source.Invalidate();return result;
  }
  CatalogJsonSourceShape completed;
  try
  {
    CatalogJsonReadWindow window;window.context=operation;window.before_window=TextureOverrideLoadOperationSource::BeforeJsonWindow;
    const auto root = ParseAndCloseCatalogFileJson(in,CatalogJsonKind::Overrides,true,&completed,operation?&window:nullptr);
    source.JsonCompleted(completed);
    return CompileTextureOverridesJson(root);
  }
  catch (const nlohmann::json::exception &e)
  {
    source.Invalidate();
    std::cerr << "TextureOverrides: parse error " << path << ": " << e.what()
              << std::endl;
  }
  return result;
}

TextureOverrideMap LoadFromYaml(const std::filesystem::path &path,
    TextureOverrideSourceReceipt &receipt,const TextureOverrideSourceObserver *observer)
{
  // Empty prefix incl typed counter locale declared before result/map/line.
  detail::TextureOverrideFileSource source(receipt,false,observer);
  TextureOverrideMap result;
  std::ifstream in(path);
  if (!in.is_open())
  {
    source.Invalidate();return result;
  }
  if(!BoundTextureOverrideYamlCounterSource().supported){source.Invalidate();return ParseTextureOverridesYaml(in);}
  detail::CountedTextureOverrideYamlBuffer counter(in.rdbuf(),source);
  detail::ScopedTextureOverrideYamlBuffer restore(in,&counter,source);
  return ParseTextureOverridesYaml(in);
}

} // namespace

TextureOverrideMap CompileTextureOverridesJson(const nlohmann::json &root)
{
  TextureOverrideMap result;
  if (!root.is_object())
  {
    return result;
  }
  for (const auto &[blockName, blockVal] : root.items())
  {
    std::vector<TextureFaceOverride> overrides;
    if (blockVal.is_array())
    {
      for (const auto &entry : blockVal)
      {
        ParseOverrideEntry(entry, overrides);
      }
    }
    else if (blockVal.is_object())
    {
      if (blockVal.contains("overrides") && blockVal["overrides"].is_array())
      {
        for (const auto &entry : blockVal["overrides"])
        {
          ParseOverrideEntry(entry, overrides);
        }
      }
      else
      {
        ParseOverrideEntry(blockVal, overrides);
      }
    }
    if (!overrides.empty())
    {
      result[blockName] = std::move(overrides);
    }
  }
  return result;
}

TextureOverrideMap ParseTextureOverridesYaml(std::istream &in)
{
  TextureOverrideMap result;
  std::string currentBlock;
  std::vector<TextureFaceOverride> currentOverrides;
  TextureFaceOverride currentEntry;
  std::string line;
  while (std::getline(in, line))
  {
    const std::string trimmed = Trim(line);
    if (trimmed.empty() || trimmed[0] == '#')
    {
      continue;
    }
    if (trimmed[0] != ' ' && trimmed[0] != '\t' && trimmed.back() == ':')
    {
      if (!currentBlock.empty())
      {
        CommitOverrideEntry(currentOverrides, currentEntry);
        if (!currentOverrides.empty())
        {
          result[currentBlock] = std::move(currentOverrides);
        }
        currentOverrides.clear();
      }
      currentBlock = trimmed.substr(0, trimmed.size() - 1);
      currentBlock = Trim(currentBlock);
      continue;
    }
    if (trimmed.rfind("- ", 0) == 0)
    {
      CommitOverrideEntry(currentOverrides, currentEntry);
      continue;
    }
    const auto colon = trimmed.find(':');
    if (colon == std::string::npos)
    {
      continue;
    }
    const std::string key = Trim(trimmed.substr(0, colon));
    const std::string value = Trim(trimmed.substr(colon + 1));
    if (key == "faces")
    {
      ParseFacesBracketList(value, currentEntry);
    }
    else if (key == "stem")
    {
      currentEntry.Stem = value;
    }
  }
  if (!currentBlock.empty())
  {
    CommitOverrideEntry(currentOverrides, currentEntry);
    if (!currentOverrides.empty())
    {
      result[currentBlock] = std::move(currentOverrides);
    }
  }
  return result;
}

TextureOverrideMap LoadTextureOverrides(const std::filesystem::path &packRoot,
    TextureOverrideSourceReceipt *source,const TextureOverrideSourceObserver *observer,
    const TextureOverrideLoadOperationConsumer *operationConsumer)
{
  TextureOverrideSourceReceipt local;auto &receipt=source?*source:local;
  TextureOverrideLoadOperationSource operation(packRoot,receipt,operationConsumer);
  OverrideOperationContext context{operation,observer};
  const TextureOverrideSourceObserver bridge{&context,OverrideOperationContext::Before};
  const auto *feed=operationConsumer?&bridge:observer;
  const auto jsonPath = packRoot / "texture_overrides.json";
  const auto yamlPath = packRoot / "texture_overrides.yaml";
  if (std::filesystem::exists(jsonPath))
  {
    operation.ExpectJson();
    return LoadFromJson(jsonPath,receipt,feed,operationConsumer?&operation:nullptr);
  }
  if (std::filesystem::exists(yamlPath))
  {
    operation.ExpectYaml();
    return LoadFromYaml(yamlPath,receipt,feed);
  }
  return {};
}

} // namespace cutum
