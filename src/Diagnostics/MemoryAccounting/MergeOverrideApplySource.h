#pragma once

#include "ResourcePacks/TextureOverrideSource.h"
#include <string>

namespace cutum
{

struct MergeOverrideMapSource
{
  enum class Kind { None, Json, Yaml };
  size_t conversion_before{},conversion_after{},map_children_upper{};
  Kind kind{};
  bool supported{},overflow{};
};

// Only the returned map from this completed ordinary call may be an input.
// The converter's declared bound covers its retained result as a subset.
// Previous packs, parser, file/stream state and conversion scratch are not
// additional live owners during application.
inline MergeOverrideMapSource ReadMergeOverrideMapSource(const TextureOverrideSourceReceipt &before,
    const TextureOverrideSourceReceipt &after,bool empty) noexcept
{
  MergeOverrideMapSource out;
  out.conversion_before=before.conversion_source_sum;
  out.conversion_after=after.conversion_source_sum;
  out.overflow=before.overflow||after.overflow;
  if (!before.supported||!after.supported||out.overflow||
      after.json_files<before.json_files||after.yaml_files<before.yaml_files||
      out.conversion_after<out.conversion_before)
    return out;

  const auto json=after.json_files-before.json_files;
  const auto yaml=after.yaml_files-before.yaml_files;
  const auto current=out.conversion_after-out.conversion_before;
  if (!json&&!yaml)
  {
    // Absent file: no face apply stage. Empty-map construction is loader work.
    out.supported=empty&&current==0;
  }
  else if ((json==1&&!yaml)||(yaml==1&&!json))
  {
    out.supported=current>0;
    out.kind=json?MergeOverrideMapSource::Kind::Json:MergeOverrideMapSource::Kind::Yaml;
    if (out.supported)
      out.map_children_upper=current;
  }
  return out;
}

struct MergeOverrideApplyAdmission
{
  MergeOverrideMapSource map;
  size_t current_map{},old_stem_bytes{},old_stem_capacity{},new_stem_length{};
  size_t additional{},compound{};
  bool namespaced{},supported{},overflow{};
};

struct MergeOverrideApplyObserver
{
  void *context{};
  void (*before)(void *,const MergeOverrideApplyAdmission &) noexcept{};
  void (*after)(void *,const MergeOverrideApplyAdmission &,bool,const std::string &) noexcept{};
};

} // namespace cutum
