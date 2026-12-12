#pragma once
#include "World/Chunks/GenerationColumnWriteSource.h"
#include <atomic>
#include <memory>

namespace cutum
{
struct BlockDefinitionCatalog;
// Conservative process-wide stamp for live prefab/provider inputs. Captured
// content snapshots remain independently owned by each original request.
inline std::atomic<uint64_t> WorldGenMutableInputRevision{1};
inline uint64_t ReadWorldGenMutableInputRevision() noexcept
{return WorldGenMutableInputRevision.load(std::memory_order_acquire);}
inline void AdvanceWorldGenMutableInputRevision() noexcept
{
  auto value=ReadWorldGenMutableInputRevision();
  while(value&&!WorldGenMutableInputRevision.compare_exchange_weak(value,
      value==UINT64_MAX?0:value+1,std::memory_order_acq_rel)){}
}
struct GenerationInputEnvironment
{
  std::weak_ptr<const void> registry;
  std::weak_ptr<const BlockDefinitionCatalog> definitions;
  uint64_t mutable_revision{};
  bool Complete() const noexcept
  {return mutable_revision&&mutable_revision!=UINT64_MAX&&!registry.expired()&&!definitions.expired();}
  bool Same(const GenerationInputEnvironment &s) const noexcept
  {return mutable_revision==s.mutable_revision&&!registry.owner_before(s.registry)&&!s.registry.owner_before(registry)&&
      !definitions.owner_before(s.definitions)&&!s.definitions.owner_before(definitions);}
};
struct GenerationQueuedInputSource
{
  GenerationColumnWriteSource write;
  GenerationInputEnvironment environment;
  bool Complete() const noexcept
  {return write.Supported()&&write.columns_upper!=UINT64_MAX&&environment.Complete();}
  bool Current(const GenerationInputEnvironment &s) const noexcept
  {return Complete()&&s.Complete()&&environment.Same(s);}
};
}
