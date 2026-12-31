#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/ResourceBlockSource.h"
#include "Diagnostics/MemoryAccounting/CatalogCandidateSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockAppendSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockLoadOperationSource.h"
#include "ResourcePacks/TextureOverrides.h"
#include "Render/Textures/TextureBase.h"
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{
// Only the fresh private LoadBlocks vector is admitted. No external vector,
// per-row scan, retained owner, completed census or previous peak is an input.
class LocalResourceBlockAppendSource
{
  const void *Owner;
  const ResourcePackBlock *Data{};
  size_t Rows{},Capacity{},Payload{};
  bool Supported,Overflow{};
public:
  explicit LocalResourceBlockAppendSource(const std::vector<ResourcePackBlock> &blocks) noexcept
      :Owner(&blocks),Data(blocks.data()),Capacity(blocks.capacity()),
       Supported(ResourceBlockAppendModelSupported()&&blocks.empty()&&blocks.capacity()==0) {}
  ResourceBlockAppendAdmission Before(const std::vector<ResourcePackBlock> &blocks,
      const CatalogCandidateEnvelope &incoming,const ResourceBlockSourceReceipt &receipt) noexcept
  {
    Supported=Supported&&Owner==&blocks&&Rows==blocks.size()&&Capacity==blocks.capacity()&&Data==blocks.data();
    ResourceBlockAppendAdmission a;a.size=blocks.size();a.capacity=blocks.capacity();a.growth=a.size==a.capacity;
    a.vector_identity=reinterpret_cast<uintptr_t>(&blocks);a.data_identity=reinterpret_cast<uintptr_t>(blocks.data());
    a.retained_payload_upper=Payload;a.incoming_source_upper=incoming.requested_heap_upper;
    a.supported=Supported&&incoming.supported&&receipt.supported&&!receipt.overflow;
    a.overflow=Overflow||incoming.overflow;
    const auto add=[&](size_t x,size_t y){detail::CandidateAdd(x,y,a.overflow);return x;};
    const auto mul=[&](size_t x,size_t y){if(y&&x>SIZE_MAX/y){a.overflow=true;return SIZE_MAX;}return x*y;};
    a.next_capacity=a.growth?std::max(add(a.size,1),add(a.capacity,a.capacity/2)):a.capacity;
    a.old_array_upper=a.capacity?add(mul(a.capacity,sizeof(ResourcePackBlock)),39):0;
    a.new_array_upper=a.growth?add(mul(a.next_capacity,sizeof(ResourcePackBlock)),39):0;
    const auto bound=BoundResourceBlockAppend(a.size,a.capacity,{Payload,0,a.supported,a.overflow});
    a.supported=a.supported&&bound.supported;a.overflow=a.overflow||bound.overflow;a.additional_upper=bound.requested_heap_upper;
    a.compound_upper=add(add(add(a.old_array_upper,Payload),a.incoming_source_upper),a.additional_upper);
    return a;
  }
  ResourceBlockLoadedRowsSource Loaded(const ResourceBlockSourceReceipt &receipt) const noexcept
  {
    const bool overflow=Overflow||receipt.overflow||receipt.append_overflow;
    const bool known=Supported&&receipt.supported&&!overflow;
    return {Data,Rows,Capacity,known?Payload:0,known,overflow};
  }
  void Commit(const std::vector<ResourcePackBlock> &blocks,const ResourceBlockAppendAdmission &a,
      ResourceBlockSourceReceipt &receipt) noexcept
  {
    const bool shape=a.size<SIZE_MAX&&blocks.size()==a.size+1&&blocks.capacity()==a.next_capacity;
    Supported=Supported&&shape;receipt.append_supported=receipt.append_supported&&shape;
    detail::CandidateAdd(Payload,a.incoming_source_upper,Overflow);
    Rows=blocks.size();Capacity=blocks.capacity();Data=blocks.data();
    detail::CandidateAdd(receipt.appended_rows,1,receipt.append_overflow);
    receipt.append_overflow=receipt.append_overflow||Overflow;
  }
};
struct ResourceBlockJsonOperationContext
{
  ResourceBlockLoadOperationSource &operation;
  LocalResourceBlockAppendSource &append;
  const ResourceBlockSourceReceipt &receipt;
  static void BeforeWindow(void *ctx,const CatalogJsonSourceShape &shape) noexcept
  {
    auto &source=*static_cast<ResourceBlockJsonOperationContext *>(ctx);
    source.operation.Before(ResourceBlockLoadStep::JsonWindow,source.append.Loaded(source.receipt),&shape);
  }
};
} // namespace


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
  const bool empty_append=append_attempts==0;
  append_supported=(empty_append||append_supported)&&(source.append_attempts==0||source.append_supported);
  append_overflow=append_overflow||source.append_overflow;
  detail::CandidateAdd(append_attempts,source.append_attempts,append_overflow);
  detail::CandidateAdd(appended_rows,source.appended_rows,append_overflow);
  detail::CandidateAdd(append_growth_attempts,source.append_growth_attempts,append_overflow);
  // Maximum of ONE local append compound phase, never a sum of past peaks.
  append_local_peak_source_upper=std::max(append_local_peak_source_upper,source.append_local_peak_source_upper);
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

void ResourceBlockSourceReceipt::ObserveAppend(const ResourceBlockAppendAdmission &phase) noexcept
{
  append_supported=(append_attempts==0||append_supported)&&phase.supported;
  append_overflow=append_overflow||phase.overflow;
  detail::CandidateAdd(append_attempts,1,append_overflow);
  if(phase.growth)detail::CandidateAdd(append_growth_attempts,1,append_overflow);
  append_local_peak_source_upper=std::max(append_local_peak_source_upper,phase.compound_upper);
}

std::vector<ResourcePackBlock>
UResourcePack::LoadBlocks(const ResourcePackManifest &manifest,
    ResourceBlockSourceReceipt *source,const ResourceBlockSourceObserver *observer,
    ResourceBlockLoadedRowsSource *loadedSource,const ResourceBlockLoadOperationConsumer *operationConsumer)
{
  if (loadedSource)
    *loadedSource={};
  ResourceBlockSourceReceipt local;
  auto &receipt=source?*source:local;
  std::vector<ResourcePackBlock> blocks;
  LocalResourceBlockAppendSource append_source(blocks);
  ResourceBlockLoadOperationSource loadOperation(manifest,operationConsumer);
  loadOperation.Before(ResourceBlockLoadStep::Scan,append_source.Loaded(receipt));
  const fs::path blocksDir = manifest.Root / "blocks";
  if (!fs::exists(blocksDir))
  {
    if (loadedSource)
      *loadedSource=append_source.Loaded(receipt);
    loadOperation.Complete(append_source.Loaded(receipt),receipt);
    return blocks;
  }
  fs::directory_iterator entries(blocksDir);
  loadOperation.After(true);
  for (const auto &entry : entries)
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
      ResourceBlockJsonOperationContext context{loadOperation,append_source,receipt};
      CatalogJsonReadWindow window;window.context=&context;window.before_window=ResourceBlockJsonOperationContext::BeforeWindow;
      const auto d=ParseAndCloseCatalogFileJson(file,CatalogJsonKind::ResourceBlocks,true,&completed,
          operationConsumer?&window:nullptr);
      loadOperation.After(true);
      // Same exact closed logical stream, BEFORE any BlockDefinition scratch,
      // strings/maps/defaults or aggregate Append/vector reallocation.
      receipt.Admit(completed);
      const auto retained_row_source=BoundResourceBlockRetainedRowSource(completed);
      loadOperation.Before(ResourceBlockLoadStep::Conversion,append_source.Loaded(receipt),&completed,&retained_row_source);
      if(observer && observer->before_candidate)
        observer->before_candidate(observer->context,receipt,completed,!file.is_open());
      ParsedBlockJson parsed = ParseBlockFromJson(d, true);
      loadOperation.After(true);
      if (!parsed.Valid)
      {
        std::cerr << "UResourcePack: skip invalid block " << entry.path()
                  << std::endl;
        continue;
      }
      const auto phase=append_source.Before(blocks,retained_row_source,receipt);
      receipt.ObserveAppend(phase); // Prospective source BEFORE adoption/growth.
      loadOperation.Before(ResourceBlockLoadStep::Append,append_source.Loaded(receipt),&completed,nullptr,&phase);
      if(observer&&observer->before_append)observer->before_append(observer->context,receipt,phase);
      try {AppendResourcePackBlock(blocks,std::move(parsed));loadOperation.After(true);}
      catch(...) {
        loadOperation.After(false);
        if(observer&&observer->after_append)observer->after_append(observer->context,receipt,phase,blocks,false);
        throw;
      }
      append_source.Commit(blocks,phase,receipt); // Only actual success adds one live row source.
      if(observer&&observer->after_append)observer->after_append(observer->context,receipt,phase,blocks,true);
    }
    catch (const json::exception &e)
    {
      loadOperation.After(false);
      if(!completed.success)receipt.supported=false;
      std::cerr << "UResourcePack: parse error " << entry.path() << ": "
                << e.what() << std::endl;
    }
  }
  if (loadedSource)
    *loadedSource=append_source.Loaded(receipt);
  loadOperation.Complete(append_source.Loaded(receipt),receipt);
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
    TextureOverrideSourceReceipt *source,const TextureOverrideSourceObserver *observer,
    const TextureOverrideLoadOperationConsumer *operation)
{
  return LoadTextureOverrides(manifest.Root,source,observer,operation);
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
