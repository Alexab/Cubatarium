#pragma once

#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <string>
#include <system_error>

namespace cutum
{
// A save that keeps finding the same terrain column unreadable stops with this
// error instead of retrying forever, so the player can choose to quarantine
// the damaged column (see UWorld::QuarantineUnreadableTerrainColumns).
enum class WorldSaveErrc
{
  UnreadableTerrain = 1,
};

inline const std::error_category &WorldSaveCategory() noexcept
{
  struct Category final : std::error_category
  {
    const char *name() const noexcept override { return "cubatarium.world_save"; }
    std::string message(int value) const override
    {
      return value == static_cast<int>(WorldSaveErrc::UnreadableTerrain)
                 ? "saved terrain could not be read"
                 : "world save error";
    }
  };
  static const Category category;
  return category;
}

inline std::error_code MakeUnreadableTerrainSaveError() noexcept
{
  return {static_cast<int>(WorldSaveErrc::UnreadableTerrain), WorldSaveCategory()};
}

inline bool IsUnreadableTerrainSaveError(const std::error_code &error) noexcept
{
  return error.category() == WorldSaveCategory() &&
         error.value() == static_cast<int>(WorldSaveErrc::UnreadableTerrain);
}

// Save attempts that must keep failing on one column, and for how long,
// before the save asks the player instead of retrying.
inline constexpr int kUnreadableTerrainSaveAttempts = 20;
inline constexpr int kUnreadableTerrainSaveSeconds = 3;

// Session-local columns whose files the player moved into quarantine. They no
// longer block saves; their resident fragments are never written. Fixed
// capacity so the world owns no extra heap storage for this.
class QuarantinedTerrainColumns
{
public:
  static constexpr size_t kCapacity = 64;

  bool Contains(glm::ivec3 column) const noexcept
  {
    for (size_t i = 0; i < Count; ++i)
      if (Columns[i].x == column.x && Columns[i].z == column.z)
        return true;
    return false;
  }
  bool Add(glm::ivec3 column) noexcept
  {
    if (Contains(column))
      return true;
    if (Count == Columns.size())
      return false;
    Columns[Count++] = {column.x, 0, column.z};
    return true;
  }
  void Clear() noexcept { Count = 0; }
  size_t Size() const noexcept { return Count; }
  bool Full() const noexcept { return Count == Columns.size(); }

private:
  std::array<glm::ivec3, kCapacity> Columns{};
  size_t Count{0};
};
} // namespace cutum
