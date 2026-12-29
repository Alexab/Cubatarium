#include "Game/GameSession.h"

#include "App/Application.h"
#include "Commands/WorldCommands.h"
#include "Creatures/Core/Creature.h"
#include "Game/Interfaces/IUGameContent.h"
#include "Game/ModePolicy.h"
#include "World/Core/World.h"

namespace cutum
{

namespace
{

void EmitApplicationFeedback(void *ctx, const std::string &message,
                             float seconds)
{
  if (auto *app = static_cast<UApplication *>(ctx))
  {
    app->ShowInteractionMessage(message, seconds);
  }
}

} // namespace

UGameSession::UGameSession(UApplication *application,
                           std::shared_ptr<UWorld> world)
    : Application(application), World(std::move(world))
{
}

SessionFeedbackSink UGameSession::MakeFeedbackSink() const
{
  return {&EmitApplicationFeedback, Application};
}

void UGameSession::InitializeCatalog(const std::string &typesJsonPath,
                                     const IUGameContent &content)
{
  ContentCatalog.LoadTypes(typesJsonPath);
  ReindexBlockCatalog(content);
}

void UGameSession::ReindexBlockCatalog(const IUGameContent &content)
{
  ContentCatalog.IndexBlocks(content.Blocks());
  ContentCatalog.IndexObjects(content.Objects());
  ContentCatalog.IndexItems(content.Items());
  if (World)
  {
    ContentCatalog.IndexCreatures(content.Creatures());
    if (const auto &skinDefs = World->GetSkinDefinitionStorage())
    {
      ContentCatalog.IndexSkins(*skinDefs);
    }
  }
}

void UGameSession::RegisterCommands()
{
  RegisterWorldCommands(*this, Commands.GetRegistry());
}

void UGameSession::LoadLastWorld()
{
  if (Application)
  {
    Application->ScheduleEnterGame();
  }
}

void UGameSession::ResumeGame()
{
  if (Application)
  {
    Application->RequestEnterGame();
  }
}

void UGameSession::OpenLoadWorld()
{
  if (Application)
  {
    Application->ShowLoadWorld();
  }
}

void UGameSession::OpenNewWorld()
{
  if (Application)
  {
    Application->ShowNewWorld();
  }
}

void UGameSession::QuitApplication()
{
  if (Application)
  {
    Application->ScheduleQuit();
  }
}

void UGameSession::OpenSettings()
{
  if (Application)
  {
    Application->ShowSettings();
  }
}

void UGameSession::OpenWorldSettings()
{
  if (Application)
  {
    Application->ShowWorldSettings();
  }
}

bool UGameSession::HasPausedSession() const
{
  return Application && Application->HasWorldSession();
}

int UGameSession::GetHotbarCountSetting() const
{
  return Application ? Application->GetHotbarCountSetting() : 1;
}

void UGameSession::SetHotbarCountSetting(int count)
{
  if (Application)
  {
    Application->SetHotbarCountSetting(count);
  }
}

size_t UGameSession::GetBarCount() const
{
  return Inventory.GetBarCount(World.get(), GetHotbarCountSetting());
}

std::array<HotbarSlotView, 10> UGameSession::GetBarSlots(size_t barIndex) const
{
  return Inventory.GetBarSlots(World.get(), barIndex);
}

size_t UGameSession::GetActiveHotbarRow() const
{
  return Inventory.GetActiveHotbarRow(World.get());
}

std::string_view UGameSession::GetControlledDisplayName() const
{
  return UCharacterSnapshotService::GetControlledDisplayName(World.get());
}

size_t UGameSession::GetSelectedSlot(size_t barIndex) const
{
  return Inventory.GetSelectedSlot(World.get(), barIndex);
}

void UGameSession::SelectSlot(size_t barIndex, size_t slotIndex)
{
  Inventory.SelectSlot(World.get(), barIndex, slotIndex);
}

bool UGameSession::AssignSlot(size_t barIndex, size_t slotIndex,
                              const InventoryEntryRef &entry)
{
  return Inventory.AssignSlot(World.get(), GetHotbarCountSetting(),
                              GetInventoryMode(), barIndex, slotIndex, entry,
                              MakeFeedbackSink());
}

bool UGameSession::ApplyPendingAssignment(size_t barIndex, size_t slotIndex)
{
  return Inventory.ApplyPendingAssignment(
      World.get(), GetHotbarCountSetting(), GetInventoryMode(),
      GetWorldGameMode(), ContentCatalog, barIndex, slotIndex,
      MakeFeedbackSink());
}

bool UGameSession::OnPrimaryHotbarKey(int slotIndex)
{
  return Inventory.OnPrimaryHotbarKey(World.get(), GetHotbarCountSetting(),
                                      GetInventoryMode(), GetWorldGameMode(),
                                      ContentCatalog, slotIndex,
                                      MakeFeedbackSink());
}

bool UGameSession::DropOnSlot(const SlotAddress &target, int units)
{
  return Inventory.DropOnSlot(World.get(), target, units, MakeFeedbackSink());
}

void UGameSession::InventoryClick(size_t slot, bool half, bool quick,
                                  bool collect)
{
  Inventory.InventoryClick(World.get(), slot, half, quick, collect,
                           MakeFeedbackSink());
}

void UGameSession::OpenPlayerWindow(int section)
{
  if (Application)
  {
    Application->OpenPlayerWindow(section);
  }
}

bool UGameSession::PickBlockUnderCrosshair()
{
  return Inventory.PickBlockUnderCrosshair(World.get(), MakeFeedbackSink());
}

void UGameSession::DiscardInventory()
{
  Inventory.DiscardInventory(World.get(), MakeFeedbackSink());
}

void UGameSession::RecoverInventory(size_t index)
{
  Inventory.RecoverInventory(World.get(), index, MakeFeedbackSink());
}

std::vector<InventoryGroupView> UGameSession::GetGroups(ContentKind tab) const
{
  return Inventory.GetGroups(ContentCatalog, tab, GetInventoryMode());
}

std::vector<InventoryEntryView>
UGameSession::GetEntries(ContentKind tab, const std::string &groupId) const
{
  return GetEntries(tab, groupId, GetInventoryMode());
}

size_t UGameSession::GetInventorySignature() const
{
  return Inventory.GetInventorySignature(World.get());
}

bool UGameSession::HasEntries(ContentKind tab, const std::string &groupId,
                              InventoryMode mode) const
{
  return Inventory.HasEntries(World.get(), ContentCatalog, tab, groupId, mode);
}

std::vector<InventoryEntryView>
UGameSession::GetEntries(ContentKind tab, const std::string &groupId,
                         InventoryMode mode) const
{
  return Inventory.GetEntries(World.get(), ContentCatalog, tab, groupId, mode);
}

bool UGameSession::CanAssignToHotbar(const InventoryEntryRef &entry,
                                     size_t barIndex, size_t slotIndex) const
{
  return Inventory.CanAssignToHotbar(World.get(), ContentCatalog,
                                     GetHotbarCountSetting(),
                                     GetInventoryMode(), GetWorldGameMode(),
                                     entry, barIndex, slotIndex);
}

bool UGameSession::AssignToHotbar(const InventoryEntryRef &entry,
                                  size_t barIndex, size_t slotIndex)
{
  return CanAssignToHotbar(entry, barIndex, slotIndex) &&
         AssignSlot(barIndex, slotIndex, entry);
}

bool UGameSession::CanSpawnCreatureByView(const std::string &speciesId) const
{
  return World && World->CanSpawnCreatureByView(speciesId);
}

std::string
UGameSession::GetCreatureSpawnBlockedHint(const std::string &speciesId) const
{
  return World ? World->GetCreatureSpawnBlockedHint(speciesId) : std::string{};
}

WorldGameMode UGameSession::GetWorldGameMode() const
{
  return World ? World->GetGameMode() : ActiveWorldGameMode;
}

WorldDifficulty UGameSession::GetWorldDifficulty() const
{
  return World ? World->GetDifficulty() : ActiveWorldDifficulty;
}

InventoryMode UGameSession::GetInventoryMode() const
{
  if (CheatCreativeInventory || !World)
  {
    return InventoryMode::Creative;
  }
  return World->GetGameMode() == WorldGameMode::Creative
             ? InventoryMode::Creative
             : InventoryMode::Owned;
}

void UGameSession::SyncToWorldGameMode(WorldGameMode mode)
{
  CancelDrag();
  const WorldGameMode previous = ActiveWorldGameMode;
  ActiveWorldGameMode = mode;
  if (World)
  {
    World->SetGameMode(mode);
    if (UCreature *creature = World->GetControlledCreature())
    {
      auto &inv = creature->GetInventory();
      inv.SetItemDefinitions(World->GetItemDefinitionStorage());
      inv.SetCreative(mode == WorldGameMode::Creative);
    }
    World->ApplyGameModeLocomotionPolicy();
  }
  if (Application && previous != mode &&
      !ModePolicy::AllowsCreativePalette(mode))
  {
    Application->CloseCreativePalette();
  }
}

void UGameSession::SyncToWorldDifficulty(WorldDifficulty difficulty)
{
  if (World &&
      !ModePolicy::AllowsDifficultyCommand(World->GetDifficulty(), difficulty))
  {
    return;
  }
  ActiveWorldDifficulty = difficulty;
  if (World)
  {
    World->SetDifficulty(difficulty);
  }
}

bool UGameSession::ApplyHumanAppearance(const HumanAppearance &value,
                                        const std::string &skin)
{
  return UCharacterSnapshotService::ApplyHumanAppearance(World.get(), value,
                                                         skin);
}

std::optional<CreatureVitals> UGameSession::GetControlledVitals() const
{
  return UCharacterSnapshotService::GetControlledVitals(World.get());
}

size_t UGameSession::GetCharacterRecoveryCount() const
{
  return UCharacterSnapshotService::GetRecoveryCount(World.get());
}

CharacterLookSnapshot UGameSession::GetCharacterLookSnapshot() const
{
  return UCharacterSnapshotService::GetLookSnapshot(World.get());
}

CharacterPageSnapshot
UGameSession::GetCharacterPageSnapshot(size_t start, size_t count) const
{
  return UCharacterSnapshotService::GetPageSnapshot(
      World.get(), GetWorldGameMode(), GetWorldDifficulty(), start, count);
}

CharacterStatsSnapshot UGameSession::GetCharacterStatsSnapshot() const
{
  return UCharacterSnapshotService::GetStatsSnapshot(
      World.get(), GetWorldGameMode(), GetWorldDifficulty());
}

} // namespace cutum
