#pragma once
#include "Diagnostics/MemoryAccounting/MergeSourceEnvelope.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/StlSourceStorage.h"
#include <cmath>

namespace cutum
{
struct DefinitionPublicationInput
{
  size_t rows{},copied_heap_upper{};
  bool supported{},overflow{};
  size_t reserve_rows{};
};
namespace detail
{
// Pinned MSVC hash copy preserves the source factor and bucket count, then
// reinserts the rows. If the final binary32 load fits, every insertion fits.
template<class Table>
bool DefinitionHashCopySupported(const Table &table) noexcept
{
  const auto limit = table.max_load_factor();
  return std::isfinite(limit) && limit > 0.0f && table.load_factor() <= limit;
}
}

struct DefinitionPublicationInspector:detail::CatalogStorageInspector
{
  DefinitionPublicationInspector() { Input.supported = true; }
  DefinitionPublicationInput Input;
  template<class T>void Text(const T&){}
  template<class T>void Vector(const T&){}
  void Manifest(const ResourcePackManifest&){}
  void Descriptor(const MergedCubeDesc&){}
  template<class T>void Placeholder(const T&){}
  void Definition(const BlockDefinition &value){
    Input.supported=Input.supported && detail::DefinitionHashCopySupported(value.DigGroups);
    detail::CandidateAdd(Input.rows,1,Input.overflow);detail::CatalogStorageInspector::Definition(value);
  }
  template<class T>void Map(const T &value){
    if constexpr(std::is_same_v<T,std::unordered_map<std::string,BlockId>>){
      Input.supported=Input.supported && detail::DefinitionHashCopySupported(value);
      Input.reserve_rows=value.size();
      detail::CatalogStorageInspector::Map(value);for(const auto &row:value)detail::CatalogStorageInspector::Text(row.first);
    } else if constexpr(std::is_same_v<T,decltype(BlockDefinitionCatalog::ById)>) {
      Input.supported=Input.supported && detail::DefinitionHashCopySupported(value);
      detail::CatalogStorageInspector::Map(value);
    }
  }
  DefinitionPublicationInput Finish() const {
    auto input=Input;
    input.supported=input.supported && Result.unordered_model_supported;
    input.copied_heap_upper=detail::MergeCensusUpper(Result,input.overflow);
    return input;
  }
};
// Selected definition payload and name-map capacities only. Pending runtime
// definitions may be included conservatively;manifest/texture owners are not.
inline DefinitionPublicationInput InspectDefinitionPublication(const UBlockMergeRegistry &merge)
{
  std::shared_lock lock(merge.CatalogMutex);
  return merge.InspectDefinitionPublicationLocked();
}
// Unlike ordinary merge replacement, the clone also copies the existing
// ById hash table and therefore includes its source backing.
inline DefinitionPublicationInput InspectDefinitionClonePublication(
    const BlockDefinitionCatalog &expected)
{
  if constexpr (!StlSourceStorage::SupportedProfile())
    return {};

  DefinitionPublicationInspector source;
  source.Map(expected.ById);
  source.Map(expected.NameToId);
  for (const auto &entry : expected.ById)
    source.Definition(entry.second);
  return source.Finish();
}

inline CatalogCandidateEnvelope BoundDefinitionPublication(const DefinitionPublicationInput &input)
{
  CatalogCandidateEnvelope out;out.supported=input.supported;out.overflow=input.overflow;
  const auto add=[&](size_t a,size_t b){detail::CandidateAdd(a,b,out.overflow);return a;};
  const auto mul=[&](size_t a,size_t b){if(b && a>SIZE_MAX/b){out.overflow=true;return SIZE_MAX;}return a*b;};
  size_t node=0;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  node=sizeof(std::_List_node<std::pair<const BlockId,BlockDefinition>,void*>);
  out.shared_blocks_bytes=sizeof(std::_Ref_count_obj2<BlockDefinitionCatalog>);
#endif
  // ById reserve/nodes and NameToId copy/parameter map moves/default catalog
  // sentinels,plus definition deep copies/old-new string/vector bucket growth.
  // A name entry can still size the ById reserve when no definition is copied.
  const auto rows=std::max(input.rows,input.reserve_rows);
  out.requested_heap_upper=add(add(add(16384,out.shared_blocks_bytes),mul(input.copied_heap_upper,8)),
      mul(mul(rows,4),add(node,16*2*sizeof(void*)+256)));
  return out;
}
// Source for default construction under the pinned Win64 MSVC STL profile.
// Each empty hash has one list sentinel and two entries per minimum bucket.
inline CatalogCandidateEnvelope BoundInitialDefinitionCatalog()
{
  CatalogCandidateEnvelope out;
  out.supported = StlSourceStorage::SupportedProfile();
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  if (out.supported)
  {
    using ById = decltype(BlockDefinitionCatalog::ById);
    using NameToId = decltype(BlockDefinitionCatalog::NameToId);
    static_assert(sizeof(ById::iterator) == sizeof(void *) &&
                  sizeof(NameToId::iterator) == sizeof(void *));
    constexpr size_t emptyBuckets = 8 * 2 * sizeof(void *);
    out.shared_blocks_bytes = sizeof(std::_Ref_count_obj2<BlockDefinitionCatalog>);
    out.requested_heap_upper = out.shared_blocks_bytes +
        sizeof(std::_List_node<ById::value_type, void *>) +
        sizeof(std::_List_node<NameToId::value_type, void *>) + 2 * emptyBuckets;
  }
#endif
  return out;
}

struct PreparedDefinitionPublicationEnvelope
{
  size_t arguments_backing_upper{};
  size_t additional_requests_upper{};
  size_t retained_catalog_upper{};
  bool supported{}, overflow{};
};

// The two in-function move assignments use the pinned equal default allocator
// path. The input nodes and buckets transfer to the empty catalog.
inline PreparedDefinitionPublicationEnvelope BoundPreparedDefinitionPublication(
    const decltype(BlockDefinitionCatalog::ById) &byId,
    const decltype(BlockDefinitionCatalog::NameToId) &nameToId)
{
  const auto empty = BoundInitialDefinitionCatalog();
  if (!empty.supported || empty.overflow)
    return {};

  StlSourceStorage storage;
  storage.Hash(byId);
  storage.Hash(nameToId);
  for (const auto &entry : byId)
  {
    const auto &definition = entry.second;
    storage.Text(definition.Name);
    storage.Text(definition.DisplayName);
    storage.VectorBacking(definition.Types);
    for (const auto &type : definition.Types)
      storage.Text(type);
    storage.Hash(definition.DigGroups);
    for (const auto &group : definition.DigGroups)
      storage.Text(group.first);
  }
  for (const auto &entry : nameToId)
    storage.Text(entry.first);
  const auto arguments = storage.bytes.requested;
  storage.Add(empty.shared_blocks_bytes);
  return {arguments, empty.requested_heap_upper, storage.bytes.requested,
          storage.bytes.supported, storage.bytes.overflow};
}

struct TexturePublicationDomain
{
  size_t packs{},png_rows{},max_path_units{},id_max_bytes{},extra_filesystem_diagnostic_upper{};
  PlaceholderSourceInput cache;
  bool placeholder{},supported{true},overflow{};
};
// Additional staged texture tree and one sequential scan's scratch. Old target
// and cache remain entry owners;cached pixels are copied once into preparation.
// Stable default MSVC file profile. FS error text has an explicit source term.
inline CatalogCandidateEnvelope BoundTexturePublication(const TexturePublicationDomain &d,bool refresh=true)
{
  CatalogCandidateEnvelope out;out.supported=d.supported && (!d.placeholder || d.cache.supported);out.overflow=d.overflow;
  if(!refresh)return out; // all descriptor stems already present:zero requests
  const auto add=[&](size_t a,size_t b){detail::CandidateAdd(a,b,out.overflow);return a;};
  const auto mul=[&](size_t a,size_t b){if(b && a>SIZE_MAX/b){out.overflow=true;return SIZE_MAX;}return a*b;};
  size_t node=0;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  node=sizeof(std::_Tree_node<std::map<std::string,UTextureBase>::value_type,void*>);
#else
  out.supported=false;
#endif
  const auto narrow=mul(d.max_path_units,4),key=add(add(d.id_max_bytes,narrow),2);
  auto upper=add(16384,mul(d.png_rows,add(node,mul(add(add(mul(key,2),narrow),128),8))));
  if(d.packs){const auto fs=BoundCatalogFilesystemSource({d.max_path_units,0,d.id_max_bytes,false});
    out.supported=out.supported && fs.supported;out.overflow=out.overflow || fs.overflow;upper=add(upper,fs.combined_heap_upper);}
  if(d.placeholder){const auto pixels=BoundPlaceholderRegistration(d.cache);out.overflow=out.overflow || pixels.overflow;upper=add(upper,pixels.requested_heap_upper);}
  out.requested_heap_upper=add(upper,d.extra_filesystem_diagnostic_upper);return out;
}
} // namespace cutum
