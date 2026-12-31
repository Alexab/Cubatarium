#include "Render/Engine/WorldItemDrawPass.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Platform/Log.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemPresentationMath.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Items/LegacyPhysicalCargoDrawAudit.h"
#include "Render/Textures/BlockTextureLookup.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace cutum
{

namespace
{

/// Conservative world-space half-extent enclosing any transformed loose or
/// carried item geometry so pre-submit culling never rejects a visible item.
float ConservativeWorldItemBoundRadius(const WorldItem &item,
                                       const UItemDefinitionStorage *defs)
{
  const glm::vec3 baseSize = glm::max(item.physical.size, glm::vec3(1.f));
  float scale = 1.f;
  if (defs && item.stack.kind == InventoryEntryKind::Item)
  {
    if (const auto *d = defs->Get(item.stack.Id))
    {
      if (std::isfinite(d->Visual.GroundScale) && d->Visual.GroundScale > 1.f)
      {
        scale = d->Visual.GroundScale;
      }
    }
  }
  return glm::length(baseSize) * 0.5f * scale + 2.0f;
}

/// Homogeneous clip-space AABB test matching CreatureDrawClipBounds plane math.
/// Returns false only when all 8 corners lie cleanly outside a clip plane.
bool ConservativeWorldBoxIntersectsClip(const glm::mat4 &vp,
                                        const glm::vec3 &center, float radius)
{
  if (!std::isfinite(center.x) || !std::isfinite(center.y) ||
      !std::isfinite(center.z) || !std::isfinite(radius))
  {
    return true;
  }
  const glm::vec3 low = center - glm::vec3(radius);
  const glm::vec3 high = center + glm::vec3(radius);
  std::array<float, 6> maxima = {-INFINITY, -INFINITY, -INFINITY,
                                 -INFINITY, -INFINITY, -INFINITY};
  for (int x : {0, 1})
  {
    for (int y : {0, 1})
    {
      for (int z : {0, 1})
      {
        const glm::vec4 p =
            vp * glm::vec4(x ? high.x : low.x, y ? high.y : low.y,
                           z ? high.z : low.z, 1.f);
        if (!std::isfinite(p.x) || !std::isfinite(p.y) ||
            !std::isfinite(p.z) || !std::isfinite(p.w))
        {
          return true;
        }
        const float tolerance =
            .00002f * std::max({1.f, std::abs(p.x), std::abs(p.y),
                                std::abs(p.z), std::abs(p.w)});
        const std::array<float, 6> distances = {
            p.w + p.x, p.w - p.x, p.w + p.y, p.w - p.y, p.w + p.z, p.w - p.z};
        for (size_t plane = 0; plane < 6; ++plane)
        {
          maxima[plane] = std::max(maxima[plane], distances[plane] + tolerance);
        }
      }
    }
  }
  return std::none_of(maxima.begin(), maxima.end(),
                      [](float value) { return value < 0.f; });
}

} // namespace

WorldItemDrawLight
UWorldItemDrawPass::RequestDrawLight(IUWorldRenderReadModel &world,
                                     glm::vec3 position, uint64_t instance)
{
  WorldItemDrawLight light;
  light.Cell = CreatureLightSampleCell(position, [&](glm::ivec3 cell)
  {
    light.RoundedCellSolid = world.GetBlockRegistry().BlocksMovement(
        world.GetBlockWorld().GetBlock(cell));
    return light.RoundedCellSolid;
  });
  light.Sample = world.RequestSceneLightSample(light.Cell,
                                               SceneLightConsumer::Item,
                                               instance);
  return light;
}

void UWorldItemDrawPass::Draw(IUWorldRenderReadModel &world,
                              CreatureDrawQueue &queue, const glm::mat4 &vp,
                              bool frustum_culling, glm::vec3 camera,
                              float max_distance, bool local_light)
{
  const UWorldItemSystem *itemSystem = world.GetWorldItemSystem();
  if (!itemSystem)
  {
    return;
  }

  size_t submitted_requests = 0;
  size_t culled_requests = 0;
  size_t culled_items = 0;
  size_t distance_culled_items = 0;
  const auto *scope = UItemSurfaceDrawAuditScope::Current;
  const auto *defs = world.GetItemDefinitionStorage();
  const auto &registry = world.GetBlockRegistry();
  const auto *textures = registry.GetTextureStorage().get();
  const bool physicalLighting = world.IsPhysicalLightingEnabled();

  auto submit = [&](const WorldItem &i)
  {
    if (!i.creatureId)
    {
      auto model = glm::translate(glm::mat4(1), i.position);
      if (i.flying && glm::length(i.velocity) > .01f)
      {
        model *= glm::mat4_cast(
            [](glm::vec3 d)
            {
              const glm::vec3 up(0, 1, 0);
              if (d.y < -.999f)
              {
                return glm::angleAxis(3.14159265f, glm::vec3(1, 0, 0));
              }
              return glm::normalize(glm::quat(1.f + d.y, glm::cross(up, d)));
            }(glm::normalize(i.velocity)));
      }
      if (!i.flying && !i.carrierId)
      {
        if (i.stack.kind == InventoryEntryKind::Block)
        {
          const float bob = 0.055f + 0.055f * std::sin(i.age * 2.4f +
                                                       static_cast<float>(i.id));
          model = glm::translate(model, glm::vec3(0.f, bob, 0.f));
          model = glm::rotate(model, i.age * 1.1f, glm::vec3(0, 1, 0));
        }
        else
        {
          model = glm::rotate(model, i.age * .4f, glm::vec3(0, 1, 0));
        }
      }
      if (defs)
      {
        if (const auto *d = defs->Get(i.stack.Id))
        {
          model = glm::scale(model, glm::vec3(d->Visual.GroundScale));
        }
      }
      const unsigned int blockTex = UBlockTextureLookup::GetBlockAtlasTexture(
          textures, registry.GetIdByTypeName(i.stack.Id));
      const glm::vec3 profileSize = world.GetItemPhysicalProfile(i.stack).size;
      if (const auto *carrier =
              i.carrierId ? world.GetCreature(i.carrierId) : nullptr)
      {
        return WornEquipmentDrawer::SubmitCarried(
            queue, i.stack.Id, vp, model, profileSize,
            ItemCarrierRight(carrier->GetYaw()), blockTex,
            MakeItemVisualInputs(&i.stack), i.stack.instanceId, defs);
      }
      const bool legacy = WornEquipmentDrawer::SubmitLoose(
          queue, i.stack.Id, vp, model, profileSize, blockTex,
          !i.flying && !i.carrierId, MakeItemVisualInputs(&i.stack),
          i.stack.instanceId, defs);
      // An unresolved carrier still draws the fallback without cargo sampling.
      return legacy && !i.carrierId;
    }
    return false;
  };

  const auto draw = [&](const WorldItem &item)
  {
    if (item.creatureId)
    {
      return;
    }
    // Pre-submit conservative distance + frustum cull skips matrix/asset
    // resolution and queue churn for far or off-screen bodies.
    const float boundRadius = ConservativeWorldItemBoundRadius(item, defs);
    if (std::isfinite(max_distance) && max_distance >= 0.f)
    {
      const glm::vec3 delta = item.position - camera;
      const float reach = max_distance + boundRadius;
      if (glm::dot(delta, delta) > reach * reach)
      {
        ++culled_items;
        ++distance_culled_items;
        return;
      }
    }
    if (frustum_culling &&
        !ConservativeWorldBoxIntersectsClip(vp, item.position, boundRadius))
    {
      ++culled_items;
      return;
    }

    const auto first = queue.Size();
    const bool legacy = submit(item);
    const auto submitted = queue.Size() - first;
    submitted_requests += submitted;
    // Test the actual transformed item geometry, including carried parts.
    // Remove only this item's requests before flush can sample light or draw.
    const bool outside_distance =
        !queue.ItemRangeIntersectsDistance(first, camera, max_distance);
    if (outside_distance ||
        (frustum_culling && !queue.RangeIntersectsClip(first)))
    {
      queue.DiscardSince(first);
      culled_requests += submitted;
      ++culled_items;
      distance_culled_items += outside_distance ? 1 : 0;
      return;
    }
    if (submitted == 0)
    {
      return;
    }
    if (item.stack.kind == InventoryEntryKind::Block)
    {
      if (local_light)
      {
        const WorldItemDrawLight light =
            RequestDrawLight(world, item.position, item.stack.instanceId);
        glm::vec2 presentation(0.f);
        if (light.Sample.IsReady())
        {
          presentation = UnpackSceneLightNormalized(*light.Sample.packed);
        }
        queue.StampLight(first, presentation);
      }
      return;
    }
    if ((item.carrierId && !legacy) ||
        item.stack.kind != InventoryEntryKind::Item)
    {
      return;
    }
    if (!legacy)
    {
      auto *field = scope ? scope->Field : nullptr;
      if (field && field->ItemInstance == item.stack.instanceId &&
          queue.InspectRequests()[first].Kind == CreatureDrawKind::ItemSurface)
      {
        ++field->Frame.Admissions;
        field->Frame.BodyId = item.id;
        field->Frame.BodyPosition = item.position;
        field->Frame.OnSupport = !item.flying;
        if (field->Optical)
        {
          field->Frame.BodyAge = item.age;
          field->Frame.BodyVelocity = item.velocity;
          field->Frame.Flying = item.flying;
          field->Frame.Carried = item.carrierId != 0;
          field->Frame.PhysicalSize =
              world.GetItemPhysicalProfile(item.stack).size;
          if (defs)
          {
            if (const auto *definition = defs->Get(item.stack.Id))
            {
              field->Frame.GroundScale = definition->Visual.GroundScale;
            }
          }
          field->Frame.BodyInputsRecorded = true;
        }
      }
      return;
    }
    WorldItemDrawLight light;
    if (local_light)
    {
      light = RequestDrawLight(world, item.position, item.stack.instanceId);
      glm::vec2 presentation(0.f);
      if (light.Sample.IsReady())
      {
        presentation = UnpackSceneLightNormalized(*light.Sample.packed);
      }
      // A still-visible pending item receives only ambient presentation.
      queue.StampLight(first, presentation);
    }
    if (item.carrierId)
    {
      if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current;
          audit && audit->Matches(item.id, item.carrierId,
                                  item.stack.instanceId))
      {
        audit->RecordAdmission(queue, first, item.position,
                               local_light ? &light.Sample : nullptr,
                               light.Cell, light.RoundedCellSolid,
                               physicalLighting);
      }
      return;
    }
    auto *audit = scope ? scope->LegacyLoose : nullptr;
    if (!audit || audit->BodyId != item.id)
    {
      return;
    }
    ++audit->Admissions;
    audit->ItemInstance = item.stack.instanceId;
    audit->ItemId = item.stack.Id;
    audit->Position = item.position;
    audit->OnSupport = !item.flying;
    if (local_light)
    {
      ++audit->SampleRequests;
      audit->Physical = physicalLighting;
      audit->Cell = light.Cell;
      audit->RoundedCellSolid = light.RoundedCellSolid;
      audit->Sample = light.Sample;
    }
    const auto &requests = queue.InspectRequests();
    for (size_t n = first; n < requests.size(); ++n)
    {
      const auto &request = requests[n];
      audit->Primitives.push_back(
          {request.SkeletalMesh.get(), request.Mvp, glm::mat4(1.f),
           request.Texture});
    }
  };

  const auto &activeItems = itemSystem->GetActiveItems();
  const auto &dormantItems = itemSystem->GetDormantItems();
  for (const auto &i : activeItems)
  {
    draw(i);
  }
  for (const auto &i : dormantItems)
  {
    draw(i);
  }
  if (UJobStageTrace::VisualBlackTraceEnabled())
  {
    CubatariumLogInfo(
        "WorldItemDrawCull",
        "frame_epoch=" + std::to_string(world.GetStreamingFrameEpoch()) +
            " culling=" + std::to_string(frustum_culling ? 1 : 0) +
            " items=" + std::to_string(activeItems.size() + dormantItems.size()) +
            " submitted_requests=" + std::to_string(submitted_requests) +
            " culled_items=" + std::to_string(culled_items) +
            " distance_culled_items=" + std::to_string(distance_culled_items) +
            " max_distance=" + std::to_string(max_distance) +
            " culled_requests=" + std::to_string(culled_requests) +
            " retained_requests=" +
            std::to_string(submitted_requests - culled_requests));
  }
}

} // namespace cutum
