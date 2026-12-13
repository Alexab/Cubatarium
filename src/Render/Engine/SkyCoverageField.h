#pragma once

#include "Core/Memory/NativeThreadStack.h"
#include <chrono>
#include <future>
#include <utility>
#include <glm/vec2.hpp>
#include <new>
#include <system_error>
#include <vector>

namespace cutum
{
// One displayed field and one independently owned build. Invalidating a
// running std::async future by assigning {} could wait on the render thread.
class SkyCoverageField
{
public:
  using Pixels = std::vector<uint8_t>;
  static constexpr float WorldSize = 8192.0f;

  void Invalidate()
  {
    Discard = true;
    Pixels{}.swap(Current);
    LastStart = -1.f;
    Installed = {};
  }

  bool Busy() const { return Pending.valid(); }
  const Pixels &Data() const { return Current; }
  glm::vec2 Center() const { return Installed.center; }
  int Resolution() const { return Installed.resolution; }

  template<class Request, class Compute>
  bool Update(Request request, glm::vec2 center, int resolution, float now, Compute compute)
  {
    const Key target{request.seed, center, resolution};
    if (!Current.empty() && (Installed.seed != target.seed || now < LastStart))
      Invalidate();
    if (Busy() && (request.uniform || !Building.Matches(target)))
      Discard = true;
    bool changed = false;
    try
    {
      if (Busy() && Pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
      {
        auto result = Pending.get();
        if (!Discard && result.size() == size_t(resolution) * resolution)
        {
          Current = std::move(result);
          Installed = Building;
          changed = true;
        }
        else if (!Discard)
          LastStart = -1.f;
      }

      // Check the installed key after collection, including center and size.
      const bool due = Current.empty() || !Installed.Matches(target) ||
                       LastStart < 0.f || now - LastStart >= 1.f ||
                       Uniform != request.uniform ||
                       (request.uniform && UniformValue != request.uniform_value);
      if (!due)
        return changed;
      if (Current.empty() || request.uniform)
      {
        compute(request, center, WorldSize, resolution, Current);
        Installed = target;
        Uniform = request.uniform;
        UniformValue = request.uniform_value;
        LastStart = now;
        return true;
      }
      if (!Busy())
      {
        Pending = std::async(std::launch::async, [request, center, resolution, compute]()
        {
          const NativeThreadStackOwner owner(NativeThreadKind::SkyField);
          Pixels result;
          compute(request, center, WorldSize, resolution, result);
          return result;
        });
        Discard = false;
        Building = target;
        LastStart = now;
        Uniform = false;
      }
    }
    catch (const std::bad_alloc &)
    {
      LastStart = -1.f;
    }
    catch (const std::system_error &)
    {
      LastStart = -1.f;
    }
    return changed;
  }

private:
  struct Key
  {
    uint32_t seed{};
    glm::vec2 center{0.f};
    int resolution{};
    bool Matches(const Key &other) const
    {
      return seed == other.seed && center == other.center && resolution == other.resolution;
    }
  };
  Key Installed{}, Building{};
  Pixels Current;
  std::future<Pixels> Pending;
  float LastStart{-1.f};
  uint8_t UniformValue{};
  bool Uniform{}, Discard{};
};
} // namespace cutum
