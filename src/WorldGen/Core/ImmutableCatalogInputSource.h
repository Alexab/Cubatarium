#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <memory>
namespace cutum
{
class UObjectFeatureConfigStorage;
class UWorldGenRefs;
class UWorldGenPack;
class UObjectLibrary;
// Opaque birth record for a fresh immutable compiler result. No registry of
// historical objects,owning payload lease or output graph inspection.
class ImmutableCatalogInputSource
{
  friend class UObjectFeatureConfigStorage;
  friend class UWorldGenRefs;
  friend class UWorldGenPack;
  friend class UObjectLibrary;
public:
  enum class Kind {Unknown,Features,Refs,Pack,Prefab};
private:
  std::weak_ptr<const void> Control;
  const void *Target{};
  NameStorageEnvelope Body{0,false,false};
  Kind Type{Kind::Unknown};
  template<class T> void Declare(const std::shared_ptr<const T> &root,Kind type,const NameStorageEnvelope &body) noexcept
  {Control=root;Target=root.get();Type=type;Body=body;}
public:
  template<class T> NameStorageEnvelope ReadFor(const std::shared_ptr<const T> &root,Kind expected) const noexcept
  {
    if(!root||!root.use_count()||Type!=expected||Target!=root.get()||Control.expired()||
      Control.owner_before(root)||root.owner_before(Control))return {0,false,false};
    return Body;
  }
};
template<class T> struct CatalogInputSourcePublication
{
  std::shared_ptr<const T> root;
  ImmutableCatalogInputSource source;
};
} // namespace cutum
