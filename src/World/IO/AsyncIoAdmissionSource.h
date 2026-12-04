#pragma once
#include "World/IO/AsyncIoStorage.h"
#include <atomic>
#include <memory>
#include <optional>

namespace cutum
{
// Caps belong to the actual credit producers. Counts describe this query;
// they are neither historical peaks nor a complete world/column domain.
struct AsyncIoAdmissionSource
{
  const void *io{};
  std::array<std::weak_ptr<std::atomic<size_t>>,kAsyncIoCreditKinds> owners;
  std::array<size_t,kAsyncIoCreditKinds> admitted{},limits{};
  std::array<size_t,3> completed{};
  unsigned covered{};

  bool Complete() const noexcept
  {
    if(!io || covered!=15)return false;
    size_t total=0;
    for(size_t i=0;i<limits.size();++i)
    {
      if(owners[i].expired() || !limits[i] || admitted[i]>limits[i] || limits[i]>SIZE_MAX-total)return false;
      total+=limits[i];
    }
    for(size_t i=0;i<completed.size();++i)if(completed[i]>admitted[i])return false;
    return true;
  }
  std::optional<size_t> TotalSlotsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    size_t total=0;for(auto limit:limits)total+=limit;return total;
  }
};
}
