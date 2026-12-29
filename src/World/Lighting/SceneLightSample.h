#pragma once

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

namespace cutum
{
enum class SceneLightPolicy
{
  Physical,
  Flat
};

enum class SceneLightState
{
  Missing,
  Transient,
  Computed,
  FlatConstant,
  BoundaryConstant
};

enum class SceneLightConsumer
{
  FirstPersonItem,
  Creature,
  Item
};

/// Main-thread point sample. Constants are intentional rendering policy, not
/// physical calculation receipts. Uncertified bytes are never returned as
/// light.
struct SceneLightSample
{
  SceneLightState state{SceneLightState::Missing};
  std::optional<uint8_t> packed;
  uint64_t field_incarnation{0};
  uint64_t field_revision{0};

  bool IsReady() const { return packed.has_value(); }
};

/// Normalized (sky, block) light pair in [0, 1] from a packed light byte.
inline glm::vec2 UnpackSceneLightNormalized(uint8_t packed)
{
  const float sky = static_cast<float>(packed & 0x0F) / 15.0f;
  const float block = static_cast<float>((packed >> 4) & 0x0F) / 15.0f;
  return glm::vec2(sky, block);
}

/// Block cell whose light a creature or world item takes: the cell holding the
/// body centre (blocks are centred on integers, so floor(x + 0.5)), or the one
/// above it when that cell is solid.
template <typename IsSolid>
glm::ivec3 CreatureLightSampleCell(const glm::vec3 &bodyCenter,
                                   const IsSolid &isSolid)
{
  const glm::ivec3 cell(static_cast<int>(std::floor(bodyCenter.x + 0.5f)),
                        static_cast<int>(std::floor(bodyCenter.y + 0.5f)),
                        static_cast<int>(std::floor(bodyCenter.z + 0.5f)));
  if (isSolid(cell))
  {
    return cell + glm::ivec3(0, 1, 0);
  }
  return cell;
}
} // namespace cutum
