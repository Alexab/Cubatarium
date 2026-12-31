#pragma once
#include "WorldGen/Core/ProceduralSettings.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "World/View/WorldViewSettings.h"
#include "Game/WorldGameMode.h"
#include "Game/WorldDifficulty.h"
namespace cutum {
class UApplication;class IUGuiMenuHost;
struct ApplicationReturnMenuAction {UApplication *owner;void operator()() const;};
struct ApplicationShowMenuAction {UApplication *owner;void operator()() const;};
struct ApplicationRetrySaveAction {UApplication *owner;void operator()() const;};
struct ApplicationScheduleRetrySaveAction {UApplication *owner;void operator()() const;};
struct ApplicationScheduleShowMenuAction {UApplication *owner;void operator()() const;};
struct ApplicationChooseSaveFolderAction {UApplication *owner;void operator()() const;};
struct ApplicationScheduleChooseSaveFolderAction {UApplication *owner;void operator()() const;};
struct ApplicationQuarantineTerrainAction {UApplication *owner;void operator()() const;};
struct ApplicationScheduleQuarantineTerrainAction {UApplication *owner;void operator()() const;};
struct ApplicationShutdownCompleteAction {UApplication *owner;void operator()() const;};
// The host owns the pending slot. Its dialog may retire before dispatch.
// Const fields preserve the original by-value lambda capture types,including
// their potentially throwing copies when a function wrapper moves a target.
struct CreateWorldMenuAction {
  IUGuiMenuHost *owner;const ProceduralSettings settings;ResourcePackSelection packs;
  const WorldViewSettings view;const WorldGameMode gameMode;const WorldDifficulty difficulty;
  const bool allowCheats{true};
  void operator()() const;
};
struct LoadWorldMenuAction {IUGuiMenuHost *owner;const std::string worldName;void operator()() const;};
} // namespace cutum
