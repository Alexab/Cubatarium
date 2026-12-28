#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include <mutex>

namespace cutum
{
// Only the owning thread touches its string. Publish changes in retained
// allocator requests, never addresses or borrowed text. The common path
// reuses existing capacity and requires no shared synchronization.
class CatalogNameBuffer
{
public:
  enum class Source {Registry,Merge};
  struct State
  {
    uint64_t revision{1};
    size_t changing{};
    std::array<size_t,2> owners{},bytes{};
    bool Stable() const noexcept
    {
      return revision && !changing && StlSourceStorage::SupportedProfile() &&
          bytes[0]<=SIZE_MAX-bytes[1];
    }
    bool Current() const noexcept
    {return Stable() && revision==CatalogNameBuffer::Read().revision;}
  };
  static State Read() noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Live;
  }
  static constexpr size_t StaticBytes() noexcept {return sizeof(Lock)+sizeof(Live);}

  template<Source S> class Local
  {
    std::string value;
    static constexpr size_t index=static_cast<size_t>(S);
    struct Resize
    {
      const std::string &text;
      NameStorageEnvelope before;
      explicit Resize(const std::string &s) noexcept:text(s),before(ReadRuntimeLabelInputSource(s).payload)
      {
        std::lock_guard<std::mutex> guard(Lock);
        if (!Live.revision || !++Live.revision) return;
        ++Live.changing;
      }
      ~Resize()
      {
        const auto after=ReadRuntimeLabelInputSource(text).payload;
        std::lock_guard<std::mutex> guard(Lock);
        if (!Live.revision || !++Live.revision) return;
        auto &count=Live.owners[index];
        auto &total=Live.bytes[index];
        if (!Live.changing || before.overflow || after.overflow ||
            !before.supported || !after.supported || total<before.requested ||
            (before.requested && !count) || after.requested>SIZE_MAX-(total-before.requested))
        {Live.revision=0;return;}
        --Live.changing;
        total=total-before.requested+after.requested;
        count=count-size_t(before.requested!=0)+size_t(after.requested!=0);
      }
    };
  public:
    Local()=default;
    Local(const Local &)=delete;
    Local &operator=(const Local &)=delete;
    ~Local() {Clear();}
    std::string &Value() noexcept {return value;}
    const std::string &Assign(const std::string &next)
    {
      // Pinned MSVC char assignment reuses the buffer if the text fits.
      if (next.size()<=value.capacity()) value=next;
      else
      {
        Resize update(value);
        value=next;
      }
      return value;
    }
    void Clear() noexcept
    {
      if (!NameStorageExternalBytes(value)) {value.clear();return;}
      Resize update(value);
      std::string{}.swap(value);
    }
  };
private:
  static inline std::mutex Lock;
  static State Live;
};
inline CatalogNameBuffer::State CatalogNameBuffer::Live{};
}
