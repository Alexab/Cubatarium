#pragma once
#include <glm/vec3.hpp>
#include <cstddef>
#include <vector>

namespace cutum
{
// One lazy allocation for the bounded deferred FIFO. Removed entries
// own no payload. Keep the buffer on clear to avoid churn on focus changes.
class DeferredRemeshRing
{
  std::vector<glm::ivec3> slots;
  size_t first{}, used{};
public:
  static constexpr size_t Capacity=256;
  size_t size() const noexcept { return used; }
  size_t allocated() const noexcept { return slots.capacity(); }
  bool empty() const noexcept { return !used; }
  const glm::ivec3 &operator[](size_t i) const noexcept { return slots[(first+i)%Capacity]; }
  const glm::ivec3 &front() const noexcept { return (*this)[0]; }
  bool Push(glm::ivec3 coord)
  {
    if (used==Capacity) return false;
    if (slots.empty()) slots.resize(Capacity);
    slots[(first+used)%Capacity]=coord;
    ++used;
    return true;
  }
  void pop_front() noexcept
  {
    if (!used) return;
    first=(first+1)%Capacity;
    --used;
  }
  void clear() noexcept { first=used=0; }
  void Erase(glm::ivec3 coord) noexcept
  {
    for (size_t i=0;i<used;++i)
    {
      if ((*this)[i]!=coord) continue;
      for (size_t j=i+1;j<used;++j)
        slots[(first+j-1)%Capacity]=(*this)[j];
      --used;
      return;
    }
  }
};
}
