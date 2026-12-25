#ifndef BLOCKINPUTCONTROLLER_H
#define BLOCKINPUTCONTROLLER_H

#include "App/Platform/InputManager.h"
#include "App/Settings/UiSettings.h"
#include "Game/Inventory/InventoryTypes.h"
#include <chrono>
#include <glm/glm.hpp>
#include <memory>

struct GLFWwindow;

namespace cutum
{

class UApplication;
class UGeometryEngine;
class UWorld;

struct BlockInputContext
{
  std::shared_ptr<UWorld> World;
  UGeometryEngine *Geometries{nullptr};
  const UiSettings *Ui{nullptr};
  GLFWwindow *Window{nullptr};
  UApplication *App{nullptr};
};

class UBlockInputController
{
public:
  void OnMouseButton(MouseButton Button, bool Pressed, glm::vec2 pos,
                     const BlockInputContext &ctx);
  void OnMouseMove(glm::vec2 pos, glm::vec2 delta,
                   const BlockInputContext &ctx);
  void OnKeyDelete(const BlockInputContext &ctx);
  void Tick(float dt, const BlockInputContext &ctx);

  void OnQuickTap(const BlockInputContext &ctx);
  void CancelPointerInteraction(const BlockInputContext &ctx);

  bool IsRightLookActive() const { return RightLookActive; }

private:
  const InventoryEntryRef *GetActiveEntry(const BlockInputContext &ctx) const;

  void HandleLeftPress(const BlockInputContext &ctx);
  void HandleLeftRelease(float holdSeconds, const BlockInputContext &ctx);
  void HandleRightPress(glm::vec2 pos, const BlockInputContext &ctx);
  void HandleRightRelease(const BlockInputContext &ctx);

  void TryUseActiveSlot(const BlockInputContext &ctx);
  /// Feeds the animal under the aim or orders a pet about.
  bool TryUseOnCreature(const BlockInputContext &ctx);
  void StartDig(const BlockInputContext &ctx, glm::ivec3 blockPos);
  void TryInstantBreak(const BlockInputContext &ctx);
  void ClearUseVisual();
  bool UpdateUseVisual(const BlockInputContext &ctx);

  std::chrono::steady_clock::time_point LeftDownTime{};
  bool LeftHeld{false};
  std::string DrawingBow, DrawingUse;
  uint64_t UseInstance{0};
  uint64_t UseActor{0}, UseSelection{0};
  std::weak_ptr<UWorld> UseWorld;
  float UseDuration{.8f};
  bool UseReady{false};
  std::chrono::steady_clock::time_point UseDownTime{};
  std::chrono::steady_clock::time_point BowDownTime{};
  bool DigStartedForHold{false};
  /// Block the armed dig targets; a different crosshair block cancels it.
  glm::ivec3 DigTarget{0};
  /// Continuous digging: earliest time the next block may start while LMB
  /// stays held after a completed break.
  std::chrono::steady_clock::time_point NextDigAllowed{};
  static constexpr float kDigRepeatSeconds = 0.25f;
  /// This hold started as a melee hit: it never digs the block behind.
  bool MeleeHold{false};
  /// The press was consumed by the debug block-inspect click.
  bool InspectClickConsumed{false};
  glm::vec2 RightDownPos{0.0f};
  bool RightPressed{false};
  bool RightLookActive{false};
  bool RightDragExceeded{false};
};

} // namespace cutum

#endif
