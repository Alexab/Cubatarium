#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include <mutex>

namespace cutum
{
// Only the thread constructing a closure reads its string storage.
// Admission must not sample while scheduling locals are being built.
class CooperativeSettingsStorage
{
public:
  struct State
  {
    uint64_t revision{1};
    size_t scheduling{}, holders{}, bytes{};
    bool Stable() const noexcept { return revision && !scheduling; }
    bool Current() const noexcept { return Stable() && revision==Read().revision; }
    bool Fits(size_t workers) const noexcept
    {
      // Two pending/in-flight requests per worker, plus a returning callable.
      return Stable() && workers<=SIZE_MAX/3 && holders<=3*workers;
    }
  };
  static State Read() noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Live;
  }
  static constexpr size_t StaticBytes() noexcept { return sizeof(Lock)+sizeof(Live); }
  struct Scheduling
  {
    Scheduling() noexcept { Change(true); }
    ~Scheduling() { Change(false); }
    Scheduling(const Scheduling &)=delete;
    Scheduling &operator=(const Scheduling &)=delete;
  private:
    static void Change(bool enter) noexcept
    {
      std::lock_guard<std::mutex> guard(Lock);
      if (!Advance()) return;
      if (enter) { if (!++Live.scheduling) Live.revision=0; }
      else if (Live.scheduling) --Live.scheduling;
      else Live.revision=0;
    }
  };
  class Credit
  {
    size_t bytes{};
  public:
    Credit()=default;
    Credit(const Credit &)=delete;
    Credit(Credit &&other) noexcept : bytes(other.bytes) { other.bytes=0; }
    void Bind(const ProceduralSettings &settings) noexcept
    {
      const auto text=ReadRuntimeTextInputSource(settings).payload;
      if (!text.requested && !text.overflow && text.supported) return;
      std::lock_guard<std::mutex> guard(Lock);
      if (!Advance()) return;
      if (bytes || !text.supported || text.overflow || text.requested>SIZE_MAX-Live.bytes ||
          Live.holders==SIZE_MAX) { Live.revision=0; return; }
      bytes=text.requested;
      Live.bytes+=bytes;
      ++Live.holders;
    }
    ~Credit()
    {
      if (!bytes) return;
      std::lock_guard<std::mutex> guard(Lock);
      if (!Advance()) return;
      if (!Live.holders || bytes>Live.bytes) { Live.revision=0; return; }
      Live.bytes-=bytes;
      --Live.holders;
    }
  };
private:
  static inline std::mutex Lock;
  static State Live;
  static bool Advance() noexcept { return Live.revision && ++Live.revision; }
};
inline CooperativeSettingsStorage::State CooperativeSettingsStorage::Live{};
}
