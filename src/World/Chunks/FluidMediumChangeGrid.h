#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>
#include <glm/vec3.hpp>

namespace cutum
{

// Owned by one normal renderer domain. World/chunk clocks hold only a weak
// dependency and never call a renderer or GL operation from a mutation.
class FluidMediumChangeGrid
{
public:
  FluidMediumChangeGrid(glm::ivec3 origin, glm::ivec3 extent, int count)
      : Origin(origin), Extent(extent), States(static_cast<size_t>(count)),
        Queue(static_cast<size_t>(count))
  {}

  void SourceChanged(glm::ivec3 section) noexcept
  {
    DemoteAt(section);
    if (section.y > std::numeric_limits<int>::min())
    {
      --section.y; // this section supplies the lower page's top halo
      DemoteAt(section);
    }
  }

  void SourceCleared() noexcept { Cleared = true; Changed = true; }
  void WatchCandidate(int index) noexcept { Candidate = index; Changed = false; }
  void StopCandidate() noexcept { Candidate = -1; Changed = false; }
  bool CandidateChanged() const noexcept { return Changed; }
  bool WasCleared() const noexcept { return Cleared; }

  bool Ready(int index) const noexcept
  {
    return !Cleared && States[index] == State::Ready;
  }

  bool Pending(int index) const noexcept { return States[index] == State::Clear; }

  void Publish(int index) noexcept
  {
    States[index] = State::Ready;
  }

  void Uncertain(int index) noexcept
  {
    if (States[index] != State::Clear)
    {
      States[index] = State::Clear;
      // Coalescing guarantees at most one outstanding entry for every index.
      Queue[Tail] = index;
      Tail = (Tail + 1) % Queue.size();
      ++Count;
    }
  }

  bool HasPending() const noexcept { return Count != 0; }
  int Front() const noexcept { return Queue[Head]; }

  void AcceptClear() noexcept
  {
    States[Front()] = State::Missing;
    Head = (Head + 1) % Queue.size();
    --Count;
  }

private:
  enum class State : uint8_t { Missing, Ready, Clear };

  void DemoteAt(glm::ivec3 section) noexcept
  {
    const int64_t x = int64_t(section.x) - Origin.x;
    const int64_t y = int64_t(section.y) - Origin.y;
    const int64_t z = int64_t(section.z) - Origin.z;
    if (x < 0 || y < 0 || z < 0 || x >= Extent.x || y >= Extent.y || z >= Extent.z)
      return;
    const int index = static_cast<int>(x + Extent.x * (y + Extent.y * z));
    if (index == Candidate)
      Changed = true;
    if (States[index] == State::Ready)
      Uncertain(index);
  }

  glm::ivec3 Origin, Extent;
  std::vector<State> States;
  std::vector<int> Queue;
  size_t Head{}, Tail{}, Count{};
  int Candidate{-1};
  bool Cleared{false}, Changed{false};
};

struct ChunkInputRevisionClock
{
  uint64_t Value{};
  std::weak_ptr<FluidMediumChangeGrid> Medium;

  bool HasMediumOwner() const noexcept
  {
    const std::weak_ptr<FluidMediumChangeGrid> empty;
    return Medium.owner_before(empty) || empty.owner_before(Medium);
  }

  void ContentChanged(glm::ivec3 section) const noexcept
  {
    if (const auto view = Medium.lock())
      view->SourceChanged(section);
  }

  void ContentCleared() const noexcept
  {
    if (const auto view = Medium.lock())
      view->SourceCleared();
  }
};

} // namespace cutum
