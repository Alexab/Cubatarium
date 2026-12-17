#pragma once
#include <cstddef>
#include <cstdint>
namespace cutum
{
enum class MergeTailStep { RuntimeBegin, RuntimeRow, IdsClear, DescriptorCopy,
  BindingPublish, MissingAppend, MissingSort, Warning, IdsFinish };
struct MergeTailAdmission
{
  MergeTailStep step{};
  size_t current_m{},input_extra{},sorted{},cache_domain{},missing_live{},descriptor_live{},additional{},local_compound{},compound{};
  size_t rows_before{},bindings_before{},missing_count{},missing_capacity{},id{};
  size_t runtime_expected{},runtime_visited{},runtime_attempted{},runtime_committed{},id_committed{};
  bool supported{},overflow{};
};
struct MergeTailObserver
{
  void *context{};
  void (*before)(void *,const MergeTailAdmission &) noexcept{};
  void (*after)(void *,const MergeTailAdmission &,bool) noexcept{};
};
} // namespace cutum
