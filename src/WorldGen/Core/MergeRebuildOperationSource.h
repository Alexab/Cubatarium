#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <cstddef>
#include <cstdint>

namespace cutum
{
// The implemented families end at atlas. Runtime overlay and IDs remain
// separate unqualified obligations until their real feeds join.
struct MergeRebuildOperationReceipt
{
  enum Coverage : uint32_t { Manifests=1, LoadPending=2, MapRows=4, Definitions=8,
    Overrides=16, Atlas=32, RuntimeOverlay=64, Ids=128, All=255 };
  size_t entry_registry{},input_manifests{},input_extra{},old_active{},active_retained{};
  size_t active_additional{},sorted_additional{},manifest_peak{},whole_upper{};
  size_t load_pending_peak{},prefix_peak{};
  size_t map_rows_peak{},definitions_peak{},overrides_peak{};
  size_t atlas_peak{},cache_entry_peak{};
  uint32_t coverage{};
  bool input_alias{},manifest_supported{},overflow{},whole_supported{},complete{},prefix_supported{};
  size_t Qualified() const noexcept
  {return whole_supported&&complete&&!overflow&&coverage==All?whole_upper:0;}
  static constexpr uint32_t ImplementedPrefix=Manifests|LoadPending|MapRows|Definitions|Overrides|Atlas;
  size_t QualifiedPrefix() const noexcept
  {return prefix_supported&&!overflow&&(coverage&ImplementedPrefix)==ImplementedPrefix?prefix_peak:0;}
  size_t QualifiedManifest() const noexcept
  {return manifest_supported&&!overflow&&(coverage&Manifests)?manifest_peak:0;}
};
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
