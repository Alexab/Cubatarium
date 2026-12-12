#pragma once
#include "WorldGen/Core/WorldGenPack.h"

namespace cutum
{
// One caller-owned observation interval. Records only swaps since attachment.
// Read at a quiescent boundary. No ownership of the retired catalog payloads.
class PackPublicationHistory
{
public:
  struct Entry
  {
    std::weak_ptr<const WorldGenPack> pack;
    ImmutableCatalogInputSource source;
    std::weak_ptr<const UBiomeDefinitionRegistry> registry;
    std::weak_ptr<const WorldGenBiomeMapImage> image;
    bool Released() const noexcept
    { return pack.expired() && registry.expired() && image.expired(); }
  };
  PackPublicationHistory(Entry *storage,size_t capacity);
  ~PackPublicationHistory();
  PackPublicationHistory(const PackPublicationHistory &)=delete;
  PackPublicationHistory &operator=(const PackPublicationHistory &)=delete;
  // False invalidates the entire output, including any previous sample.
  bool Read(Entry *out,size_t capacity,size_t &count);
  static constexpr size_t ObserverBytes() noexcept { return sizeof(Observer); }
private:
  friend class UWorldGenPack;
  static PackPublicationHistory *Observer;
  Entry *Storage;
  size_t Capacity;
  size_t Used{};
  bool Lost{};
  void Prune() noexcept;
  void Retire(const Entry &entry) noexcept;
};
}
