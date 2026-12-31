#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <cstddef>
#include <cstdint>

namespace cutum
{
// Current distinct cache payload only; object/control, caller input and
// returned value are separate owners. No allocation history or file owner.
struct PlaceholderRetainedSourceSnapshot
{
  size_t structural_heap_upper{},pixel_heap_upper{},path_units{},pixel_count{};
  uint64_t generation{};
  bool known{},overflow{};
  size_t Qualified() const noexcept
  {
    NameStorageEnvelope sum{structural_heap_upper,known&&!overflow,overflow};
    NameStorageAdd(sum,pixel_heap_upper);
    return sum.supported&&!sum.overflow?sum.requested:0;
  }
};
struct PlaceholderOperationAdmission
{
  PlaceholderRetainedSourceSnapshot entry;
  uintptr_t owner_identity{};
  size_t block_name_bytes{};
  int face_index{},tile_size{};
};
struct PlaceholderOperationConsumer
{
  void *context{};
  void (*before)(void *,const PlaceholderOperationAdmission &) noexcept{};
  void (*after)(void *,const PlaceholderOperationAdmission &,bool,const PlaceholderRetainedSourceSnapshot &) noexcept{};
};
} // namespace cutum
