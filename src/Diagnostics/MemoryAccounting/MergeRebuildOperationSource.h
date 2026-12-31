#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <cstddef>
#include <cstdint>

namespace cutum
{
// Current requested payload for all eight same-call source families. Foreign
// callback/provider and external object/control ownership are separate inputs.
struct MergeRebuildOperationReceipt
{
  enum Coverage : uint32_t { Manifests=1, LoadPending=2, MapRows=4, Definitions=8,
    Overrides=16, Atlas=32, RuntimeOverlay=64, Ids=128, All=255 };
  size_t entry_registry{},input_manifests{},input_extra{},old_active{},active_retained{};
  size_t active_additional{},sorted_additional{},manifest_peak{},whole_upper{};
  size_t load_pending_peak{},prefix_peak{};
  size_t map_rows_peak{},definitions_peak{},overrides_peak{};
  size_t atlas_peak{},cache_entry_peak{};
  size_t runtime_peak{},ids_peak{};
  uint32_t coverage{};
  bool input_alias{},manifest_supported{},overflow{},whole_supported{},complete{},prefix_supported{};
  size_t Qualified() const noexcept
  {return whole_supported&&complete&&prefix_supported&&manifest_supported&&!overflow&&coverage==All&&prefix_peak&&whole_upper>=prefix_peak?whole_upper:0;}
  static constexpr uint32_t ImplementedPrefix=All;
  size_t QualifiedPrefix() const noexcept
  {return prefix_supported&&!overflow&&(coverage&ImplementedPrefix)==ImplementedPrefix?prefix_peak:0;}
  size_t QualifiedManifest() const noexcept
  {return manifest_supported&&!overflow&&(coverage&Manifests)?manifest_peak:0;}
};

inline NameStorageEnvelope ComposeMergeWholeFinal(size_t current_m,size_t input_extra,
    size_t sorted,size_t cache_domain,bool supported,bool overflow) noexcept
{
  NameStorageEnvelope out{current_m,supported&&!overflow,overflow};
  NameStorageAdd(out,input_extra);NameStorageAdd(out,sorted);NameStorageAdd(out,cache_domain);return out;
}
enum class MergeOperationPhase { LoadScan, JsonWindow, BlockConversion, LocalAppend, ParentAppend,
  MapRow, DefinitionName, OverrideScan, OverrideJsonWindow, OverrideJsonConversion, OverrideYamlPrefix, OverrideFace };
struct MergeOperationPhaseAdmission
{
  MergeOperationPhase stage{};
  size_t current_m{},input_extra{},sorted{},prior_array{},prior_children{},prior_names{};
  size_t path_units{},filesystem_source{},stream_source{},loaded_array{},loaded_children{},json_source{};
  size_t incoming_source{},append_additional{},read_bytes{},local_compound{},compound{};
  size_t source_lines{},source_commas{};
  size_t cache_domain{};
  bool supported{},overflow{};
};
struct MergeOperationPhaseObserver
{
  void *context{};
  void (*before)(void *,const MergeOperationPhaseAdmission &) noexcept{};
  void (*after)(void *,const MergeOperationPhaseAdmission &,bool) noexcept{};
};

enum class MergeManifestPhase { ActiveAssignment, SortedCopy };
struct MergeManifestAdmission
{
  MergeManifestPhase phase{};
  size_t entry_registry{},input_manifests{},input_extra{},old_active{},active_retained{};
  size_t additional{},compound{};
  size_t cache_domain{};
  bool input_alias{},supported{},overflow{};
  // Captured at registry lock acquisition, before either manifest copy.
  uintptr_t registry{},prior_cache{},input_cache{};
  uint64_t generation{},prior_generation{},input_generation{};
};
inline NameStorageEnvelope ComposeMergeManifestPhase(size_t entry,size_t input,size_t added,
    bool supported,bool overflow) noexcept
{
  NameStorageEnvelope out{entry,supported&&!overflow,overflow};
  NameStorageAdd(out,input);NameStorageAdd(out,added);return out;
}
struct MergeManifestObserver
{
  void *context{};
  void (*before)(void *,const MergeManifestAdmission &) noexcept{};
  void (*after)(void *,const MergeManifestAdmission &,bool) noexcept{};
};
} // namespace cutum
