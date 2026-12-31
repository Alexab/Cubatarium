#pragma once
#include <cstdint>

namespace cutum
{
// Independent caller-side counts for comparison with global builder lifetimes.
// Only uncached loads on this thread in the named call are attributed.
class CatalogLoaderCalls
{
public:
  enum class Source { Pipeline, Creature };
  explicit CatalogLoaderCalls(Source source):expected(source),prior(current)
  {
    if (prior) prior->valid=valid=false;
    current=this;
  }
  CatalogLoaderCalls(const CatalogLoaderCalls &)=delete;
  CatalogLoaderCalls &operator=(const CatalogLoaderCalls &)=delete;
  ~CatalogLoaderCalls() {current=prior;}
  static void Begin(Source source) noexcept
  {
    if (!current) return;
    if (current->expected!=source || current->calls==UINT32_MAX)
      current->valid=false;
    else ++current->calls;
  }
  uint32_t Count() const {return calls;}
  bool Known() const {return valid;}
private:
  Source expected;
  CatalogLoaderCalls *prior;
  static inline thread_local CatalogLoaderCalls *current{};
  uint32_t calls{};
  bool valid{true};
};
}
