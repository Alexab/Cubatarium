#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory_resource>
#include <type_traits>

namespace cutum
{
// Representation policy only. The production descriptor below additionally
// checks the real map allocator and implementation node type.
constexpr bool ColumnRecordNodeProfileAdmitted(bool win64,unsigned version,long update,unsigned debug,size_t pointer_bytes) noexcept
{
  return win64&&version==145&&(update==202604L||update==202609L)&&debug==0&&pointer_bytes==8;
}
constexpr bool ColumnRecordNativeNodeProfileSupported() noexcept
{
#if defined(_WIN64) && defined(_MSVC_STL_VERSION)
  return ColumnRecordNodeProfileAdmitted(true,_MSVC_STL_VERSION,_MSVC_STL_UPDATE,_ITERATOR_DEBUG_LEVEL,sizeof(void*));
#else
  return false;
#endif
}
template<class Map> constexpr size_t ColumnRecordNodeRequestBytes() noexcept
{
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION == 145 && (_MSVC_STL_UPDATE == 202604L || _MSVC_STL_UPDATE == 202609L) && _ITERATOR_DEBUG_LEVEL == 0
  using Value=typename Map::value_type;
  using Allocator=typename Map::allocator_type;
  using Pointer=typename std::allocator_traits<Allocator>::void_pointer;
  using Node=std::_Tree_node<Value,Pointer>;
  if constexpr(std::is_same_v<typename Map::key_type,uint64_t>&&
               std::is_same_v<Allocator,std::pmr::polymorphic_allocator<Value>>&&
               std::is_same_v<Pointer,void*>&&sizeof(Node)==304&&
               alignof(Node)<=__STDCPP_DEFAULT_NEW_ALIGNMENT__)
    return sizeof(Node); // The pinned implementation uses this node for its sentinel too.
#endif
  return 0; // Unknown byte representation; never a supported zero-byte node.
}
}
