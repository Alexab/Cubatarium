#ifndef STANDING_READINESS_SAMPLE_H
#define STANDING_READINESS_SAMPLE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

/// Everything stored that column readiness and dark faces are computed from:
/// voxels, light and residency on one side, published meshes on the other.
/// Equal revisions mean equal answers.
struct ReadinessInputs
{
  uint64_t world{0};
  uint64_t meshes{0};

  bool operator==(const ReadinessInputs &other) const
  {
    return world == other.world && meshes == other.meshes;
  }
};

/// Adds the column (dx, dz) from the focus to the half it lies in.
inline void CountColumnByFacing(int dx, int dz, glm::vec2 forward, int &ahead,
                                int &behind)
{
  const float length = std::sqrt(forward.x * forward.x + forward.y * forward.y);
  const bool inFront =
      length < 0.01f || (dx == 0 && dz == 0) ||
      static_cast<float>(dx) * forward.x + static_cast<float>(dz) * forward.y >=
          0.0f;
  ++(inFront ? ahead : behind);
}

/// Unfinished columns of the focus ring while the player stands. Asking every
/// column costs several milliseconds, so a changed world is walked in slices
/// and an unchanged one is not walked at all. The view direction only splits
/// the stored columns and is exact in every frame.
class UStandingReadinessSample
{
public:
  static constexpr int kSlices = 4;
  /// Ownership of light and mesh work is not part of ReadinessInputs.
  static constexpr int kMaxAgeFrames = 30;

  void Invalidate() { Valid = false; }

  bool IsCurrent(glm::ivec2 focus, int radius,
                 const ReadinessInputs &inputs) const
  {
    const int width = 2 * std::max(0, radius) + 1;
    return Valid && NextRow >= Width && focus == Focus && width == Width &&
           inputs == Inputs && Age + 1 < kMaxAgeFrames;
  }

  /// `isUnfinished(dx, dz)` is asked for the columns of this frame's slice.
  template <typename IsUnfinished>
  void Refresh(glm::ivec2 focus, int radius, const ReadinessInputs &inputs,
               IsUnfinished isUnfinished)
  {
    const int width = 2 * std::max(0, radius) + 1;
    if (!Valid || focus != Focus || width != Width)
    {
      Focus = focus;
      Width = width;
      Unfinished.assign(static_cast<size_t>(width) * width, 0);
      Inputs = inputs;
      Walk(0, width, isUnfinished);
      NextRow = width;
      Age = 0;
      Valid = true;
      return;
    }
    if (NextRow >= Width)
    {
      if (inputs == Inputs && ++Age < kMaxAgeFrames)
      {
        return;
      }
      Inputs = inputs;
      Age = 0;
      NextRow = 0;
    }
    const int end = std::min(Width, NextRow + (Width + kSlices - 1) / kSlices);
    Walk(NextRow, end, isUnfinished);
    NextRow = end;
  }

  void Count(glm::vec2 forward, int &ahead, int &behind) const
  {
    ahead = 0;
    behind = 0;
    const int radius = Width / 2;
    for (size_t i = 0; Valid && i < Unfinished.size(); ++i)
    {
      if (Unfinished[i])
      {
        CountColumnByFacing(static_cast<int>(i) % Width - radius,
                            static_cast<int>(i) / Width - radius, forward,
                            ahead, behind);
      }
    }
  }

private:
  template <typename IsUnfinished>
  void Walk(int begin, int end, IsUnfinished &isUnfinished)
  {
    const int radius = Width / 2;
    for (int row = begin; row < end; ++row)
    {
      for (int column = 0; column < Width; ++column)
      {
        Unfinished[static_cast<size_t>(row) * Width + column] =
            isUnfinished(column - radius, row - radius) ? 1 : 0;
      }
    }
  }

  std::vector<uint8_t> Unfinished;
  glm::ivec2 Focus{0};
  ReadinessInputs Inputs;
  int Width{0};
  int NextRow{0};
  int Age{0};
  bool Valid{false};
};

/// Repeats the last dark-face answer while neither its inputs nor the camera
/// changed.
class UDarkFaceSampleGate
{
public:
  static constexpr int kMaxAgeFrames = 30;

  void Invalidate() { Valid = false; }

  bool NeedsSample(const glm::vec3 &camera, const ReadinessInputs &inputs)
  {
    if (Valid && camera == Camera && inputs == Inputs && ++Age < kMaxAgeFrames)
    {
      return false;
    }
    Camera = camera;
    Inputs = inputs;
    Age = 0;
    Valid = true;
    return true;
  }

private:
  glm::vec3 Camera{0.0f};
  ReadinessInputs Inputs;
  int Age{0};
  bool Valid{false};
};

} // namespace cutum

#endif
