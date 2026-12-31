#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace cutum
{
// Live text reservations only. A scheduler reservation spans its immutable
// snapshot and the worker request. Temporary copies have lexical lifetimes.
// Neither the fixed structs nor the buffer budget are additional strings.
class GenerationTextStorage
{
public:
  struct State
  {
    uint64_t revision{1};
    size_t snapshots{},scheduled{},threads{},copies{},temporary{},excess{};
    bool Fits(size_t capacity) const noexcept
    {
      return revision && !excess && threads<=capacity && threads<=SIZE_MAX/6 &&
          threads<=copies && copies<=6*threads && bool(copies)==bool(temporary) &&
          bool(snapshots)==bool(scheduled);
    }
    bool Current() const noexcept { return revision && revision==Read().revision; }
  };
  static State Read() noexcept
  {
    std::lock_guard guard(Lock);
    return Live;
  }
  static size_t StaticBytes() noexcept { return sizeof(Lock)+sizeof(Live); }
  static size_t ThreadBytes() noexcept { return sizeof(Depth); }
  static void Scheduled(size_t before,size_t after) noexcept
  {
    if (before==after) return;
    std::lock_guard guard(Lock);
    if (!Live.revision || !++Live.revision) return;
    Change(Live.scheduled,before,after);
    Change(Live.snapshots,bool(before),bool(after));
  }
  static void Temporary(size_t bytes,bool enter) noexcept
  {
    if (!bytes) return;
    std::lock_guard guard(Lock);
    if (!Live.revision || !++Live.revision) return;
    const auto old=Depth;
    Change(Depth,!enter,enter);
    Change(Live.threads,bool(old),bool(Depth));
    Change(Live.excess,old>6,Depth>6);
    Change(Live.copies,!enter,enter);
    Change(Live.temporary,enter?0:bytes,enter?bytes:0);
  }
private:
  static void Change(size_t &n,size_t remove,size_t add) noexcept
  {
    if (n<remove || add>SIZE_MAX-(n-remove)) Live.revision=0;
    else n=n-remove+add;
  }
  static inline thread_local size_t Depth{};
  static inline std::mutex Lock;
  static State Live;
};
inline GenerationTextStorage::State GenerationTextStorage::Live{};
}
