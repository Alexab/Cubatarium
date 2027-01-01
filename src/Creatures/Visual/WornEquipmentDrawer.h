#ifndef WORN_EQUIPMENT_DRAWER_H
#define WORN_EQUIPMENT_DRAWER_H

#include "Items/ItemVisualInputs.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <string>
#include <type_traits>

namespace cutum
{

class CreatureDrawQueue;
class UCreature;
class UItemDefinitionStorage;
class UShaderProgram;
class VisualAssetCensus;
struct InventoryEntryRef;

/// Non-owning, zero-allocation callable view for bone matrix lookup
/// (model-space matrix by name, already without bodyMat).
class BoneMatrixLookupView
{
public:
  using CallFn = bool (*)(const void *, const std::string &, glm::mat4 &);

  constexpr BoneMatrixLookupView() noexcept = default;
  constexpr BoneMatrixLookupView(std::nullptr_t) noexcept {}

  template <
      typename Fn,
      typename = std::enable_if_t<
          !std::is_same_v<std::decay_t<Fn>, BoneMatrixLookupView> &&
          std::is_invocable_r_v<bool, const Fn &, const std::string &,
                                glm::mat4 &>>>
  BoneMatrixLookupView(const Fn &fn) noexcept
      : Context(std::addressof(fn)),
        Invoke([](const void *ctx, const std::string &bone,
                  glm::mat4 &out) -> bool {
          return (*static_cast<const Fn *>(ctx))(bone, out);
        })
  {
  }

  explicit operator bool() const noexcept { return Invoke != nullptr; }
  bool operator()(const std::string &boneName, glm::mat4 &out) const
  {
    return Invoke ? Invoke(Context, boneName, out) : false;
  }

private:
  const void *Context{nullptr};
  CallFn Invoke{nullptr};
};

/// Non-owning, zero-allocation callable view for bone local-bounds lookup.
class BoneBoundsLookupView
{
public:
  using CallFn =
      bool (*)(const void *, const std::string &, glm::vec3 &, glm::vec3 &);

  constexpr BoneBoundsLookupView() noexcept = default;
  constexpr BoneBoundsLookupView(std::nullptr_t) noexcept {}

  template <
      typename Fn,
      typename = std::enable_if_t<
          !std::is_same_v<std::decay_t<Fn>, BoneBoundsLookupView> &&
          std::is_invocable_r_v<bool, const Fn &, const std::string &,
                                glm::vec3 &, glm::vec3 &>>>
  BoneBoundsLookupView(const Fn &fn) noexcept
      : Context(std::addressof(fn)),
        Invoke([](const void *ctx, const std::string &bone, glm::vec3 &low,
                  glm::vec3 &high) -> bool {
          return (*static_cast<const Fn *>(ctx))(bone, low, high);
        })
  {
  }

  explicit operator bool() const noexcept { return Invoke != nullptr; }
  bool operator()(const std::string &boneName, glm::vec3 &low,
                  glm::vec3 &high) const
  {
    return Invoke ? Invoke(Context, boneName, low, high) : false;
  }

private:
  const void *Context{nullptr};
  CallFn Invoke{nullptr};
};

using BoneMatrixLookupFn = BoneMatrixLookupView;
using BoneBoundsLookupFn = BoneBoundsLookupView;

struct WornArmorPreviewSlot
{
  std::string ItemId;
};

constexpr size_t kWornArmorSlotCount = 4;

/// Draw equipped armor overlays and loose/carried/wielded items attached to
/// humanoid bones or world transforms. All per-frame item definitions and
/// visibility flags are passed explicitly rather than read from globals.
class WornEquipmentDrawer
{
public:
  static void InspectVisualAssets(VisualAssetCensus &census);

  /// Returns true when the old indexed glTF route supplied the loose mesh.
  static bool SubmitLoose(CreatureDrawQueue &queue, const std::string &id,
                          const glm::mat4 &viewProj, const glm::mat4 &model,
                          glm::vec3 size, unsigned int blockTexture = 0,
                          bool onSupport = true,
                          const ItemVisualInputs &inputs = {},
                          uint64_t lightSampleInstance = 0,
                          const UItemDefinitionStorage *items = nullptr);

  /// Authored right-hand contact in the same centred local frame used by
  /// a held loose model; caller applies its world transform and ground scale.
  static bool LooseRightGrip(const std::string &id, glm::vec3 size,
                             glm::vec3 &contact,
                             const UItemDefinitionStorage *items = nullptr);

  /// Same legacy indexed glTF outcome as SubmitLoose for the carried fallback.
  static bool SubmitCarried(CreatureDrawQueue &queue, const std::string &id,
                            const glm::mat4 &viewProj, const glm::mat4 &model,
                            glm::vec3 size, glm::vec3 carrierRight,
                            unsigned int blockTexture = 0,
                            const ItemVisualInputs &inputs = {},
                            uint64_t lightSampleInstance = 0,
                            const UItemDefinitionStorage *items = nullptr);

  static bool CarriedContacts(const std::string &id, glm::vec3 carrierRight,
                              float scale, int hands, glm::vec3 &right,
                              glm::vec3 &left,
                              const UItemDefinitionStorage *items = nullptr);

  /// World path: read armor from creature inventory, submit into the
  /// creature draw queue.
  static void SubmitFromCreature(CreatureDrawQueue &queue,
                                 const UCreature &creature,
                                 const glm::mat4 &viewProj,
                                 const glm::mat4 &bodyMat,
                                 BoneMatrixLookupView bones,
                                 BoneBoundsLookupView bounds = {},
                                 const UItemDefinitionStorage *items = nullptr,
                                 bool allowHeadCosmetic = true,
                                 bool allowBackCosmetic = true);

  /// Hotbar (rightItem) + offhand (leftItem) held meshes.
  static void SubmitWieldedFromCreature(CreatureDrawQueue &queue,
                                        const UCreature &creature,
                                        const UItemDefinitionStorage *items,
                                        const glm::mat4 &viewProj,
                                        const glm::mat4 &bodyMat,
                                        BoneMatrixLookupView bones,
                                        BoneBoundsLookupView bounds = {},
                                        bool hidePossessedWield = false);

  /// Sheet / preview path: explicit item ids; `queue` null draws immediate.
  static void SubmitWieldedPreview(
      CreatureDrawQueue *queue, UShaderProgram *shader,
      const std::string &mainItemId, const std::string &offhandItemId,
      const UItemDefinitionStorage *items, const glm::mat4 &viewProj,
      const glm::mat4 &bodyMat, BoneMatrixLookupView bones, bool immediate,
      BoneBoundsLookupView bounds = {},
      const ItemVisualInputs &mainInputs = {},
      const ItemVisualInputs &offInputs = {});

  /// Preview overlays use the same item queue path as world equipment.
  static void SubmitPreview(
      CreatureDrawQueue &queue,
      const std::array<WornArmorPreviewSlot, kWornArmorSlotCount> &slots,
      const glm::mat4 &viewProj, const glm::mat4 &bodyMat,
      BoneMatrixLookupView bones, BoneBoundsLookupView bounds = {},
      const UItemDefinitionStorage *items = nullptr);
};

} // namespace cutum

#endif
