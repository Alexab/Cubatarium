#ifndef CHARACTER_SNAPSHOT_SERVICE_H
#define CHARACTER_SNAPSHOT_SERVICE_H

#include "Creatures/Stats/CreatureVitals.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace cutum
{

class UWorld;

/// Builds read-only character stats/look/page/vitals snapshots and applies
/// human appearance changes for the controlled creature (extracted from
/// UGameSession).
class UCharacterSnapshotService
{
public:
  static std::string_view GetControlledDisplayName(const UWorld *world);
  static std::optional<CreatureVitals> GetControlledVitals(const UWorld *world);
  static size_t GetRecoveryCount(const UWorld *world);

  static CharacterLookSnapshot GetLookSnapshot(const UWorld *world);
  static CharacterPageSnapshot GetPageSnapshot(const UWorld *world,
                                               WorldGameMode gameMode,
                                               WorldDifficulty difficulty,
                                               size_t start, size_t count);
  static CharacterStatsSnapshot GetStatsSnapshot(const UWorld *world,
                                                 WorldGameMode gameMode,
                                                 WorldDifficulty difficulty);

  static bool ApplyHumanAppearance(UWorld *world, const HumanAppearance &value,
                                   const std::string &skin);
};

} // namespace cutum

#endif // CHARACTER_SNAPSHOT_SERVICE_H
