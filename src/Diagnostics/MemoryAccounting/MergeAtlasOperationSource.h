#pragma once
#include "ResourcePacks/PlaceholderRetainedSource.h"
#include <cstddef>
#include <cstdint>
namespace cutum
{
enum class MergeAtlasStep { Containers, OwnerInsert, RawCopy, LookupKey, FileExists,
  MemoInsert, ResolvedReturn, StemAssign, Warning, Placeholder };
struct MergeAtlasAdmission
{
  MergeAtlasStep step{};
  size_t pass{},face{},current_m{},input_extra{},sorted{},cache_domain{},old_cache_payload{},current_cache_payload{};
  size_t owners{},memo{},raw_text{},resolved_text{},key_text{},filesystem{},additional{},local_compound{},compound{};
  uintptr_t cache_identity{};uint64_t cache_generation{};
  size_t cache_after_payload{};uint64_t cache_after_generation{};
  bool supported{},overflow{};
};
struct MergeAtlasObserver
{
  void *context{};
  void (*before)(void *,const MergeAtlasAdmission &) noexcept{};
  void (*after)(void *,const MergeAtlasAdmission &,bool) noexcept{};
};
struct MergeAtlasSourceFrame;
} // namespace cutum
