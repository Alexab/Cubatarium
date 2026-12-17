#include "Render/Mesh/ChunkDirtyIngress.h"
#include "Render/Mesh/ChunkDirtySet.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include <climits>

#include "World/Streaming/RelightFifoPolicy.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cutum
{
namespace
{

// A ray repair and its successor must not leave a half-installed priority
// when the second set needs a new node or bucket array.
using RepairPins = std::unordered_set<glm::ivec3, IVec3Hash>;
void PinRayPair(RepairPins &priority, RepairPins &ray, glm::ivec3 key)
{
  const bool added = priority.insert(key).second;
  try
  {
    ray.insert(key);
  }
  catch (...)
  {
    if (added)
      priority.erase(key);
    throw;
  }
}

uint64_t DirtyColumnKey(int x, int z)
{
  return (uint64_t(uint32_t(x)) << 32) | uint32_t(z);
}

int64_t HorizDist(glm::ivec3 coord, glm::ivec3 focus)
{
  return ChunkRepairHorizontalDistance({coord.x,coord.z},{focus.x,focus.z});
}

float EffectiveHorizDist(glm::ivec3 coord, glm::ivec3 focus,
                         float forward_bias_k, glm::vec2 forward_xz)
{
  const float base = static_cast<float>(HorizDist(coord, focus));
  if (forward_bias_k <= 0.0f)
  {
    return base;
  }
  const float flen =
      std::sqrt(forward_xz.x * forward_xz.x + forward_xz.y * forward_xz.y);
  if (flen < 0.01f)
  {
    return base;
  }
  const float fx = forward_xz.x / flen;
  const float fz = forward_xz.y / flen;
  const float dx = static_cast<float>(int64_t(coord.x) - focus.x);
  const float dz = static_cast<float>(int64_t(coord.z) - focus.z);
  const float clen = std::sqrt(dx * dx + dz * dz);
  if (clen < 0.01f)
  {
    return base;
  }
  const float bias = std::max(0.0f, (dx / clen) * fx + (dz / clen) * fz);
  return base - forward_bias_k * bias;
}

auto MakeDistanceKeyLess(glm::ivec3 focus_ground_chunk, int preferred_cy,
                         bool prefer_lower_cy, bool vertical_valid,
                         const std::function<bool(glm::ivec3)> &missing_mesh,
                         float forward_bias_k, glm::vec2 forward_xz,
                         int focus_radius_for_tail)
{
  return [=](const glm::ivec3 &a, const glm::ivec3 &b)
  {
    if (missing_mesh)
    {
      const bool ma = missing_mesh(a);
      const bool mb = missing_mesh(b);
      if (ma != mb)
      {
        return ma;
      }
      if (!ma && !mb && focus_radius_for_tail >= 0)
      {
        const auto ha = HorizDist(a, focus_ground_chunk);
        const auto hb = HorizDist(b, focus_ground_chunk);
        const bool oa = ha > focus_radius_for_tail;
        const bool ob = hb > focus_radius_for_tail;
        if (oa != ob)
        {
          return ob;
        }
      }
    }
    const float ea = EffectiveHorizDist(a, focus_ground_chunk, forward_bias_k,
                                        forward_xz);
    const float eb = EffectiveHorizDist(b, focus_ground_chunk, forward_bias_k,
                                        forward_xz);
    if (ea != eb)
    {
      return ea < eb;
    }
    if (vertical_valid)
    {
      if (prefer_lower_cy)
      {
        if (a.y != b.y)
        {
          return a.y < b.y;
        }
      }
      else
      {
        const auto da = ChunkRepairAxisDistance(a.y, preferred_cy);
        const auto db = ChunkRepairAxisDistance(b.y, preferred_cy);
        if (da != db)
        {
          return da < db;
        }
      }
    }
    return false;
  };
}

template <typename RandomIt>
void SortQueueRange(RandomIt begin, RandomIt end,
                    glm::ivec3 focus_ground_chunk, int preferred_cy,
                    bool prefer_lower_cy, bool vertical_valid,
                    const std::function<bool(glm::ivec3)> &missing_mesh,
                    float forward_bias_k, glm::vec2 forward_xz,
                    int focus_radius_for_tail)
{
  if (end - begin < 2)
  {
    return;
  }
  std::stable_sort(begin, end,
                   MakeDistanceKeyLess(focus_ground_chunk, preferred_cy,
                                       prefer_lower_cy, vertical_valid,
                                       missing_mesh, forward_bias_k, forward_xz,
                                       focus_radius_for_tail));
}

void SortQueue(std::vector<glm::ivec3> &q, glm::ivec3 focus_ground_chunk,
               int preferred_cy, bool prefer_lower_cy, bool vertical_valid,
               const std::function<bool(glm::ivec3)> &missing_mesh,
               float forward_bias_k, glm::vec2 forward_xz,
               int focus_radius_for_tail)
{
  SortQueueRange(q.begin(), q.end(), focus_ground_chunk, preferred_cy,
                 prefer_lower_cy, vertical_valid, missing_mesh,
                 forward_bias_k, forward_xz, focus_radius_for_tail);
}

template <typename RandomIt>
void PartialSortQueueRange(RandomIt begin, RandomIt end,
                           glm::ivec3 focus_ground_chunk, int preferred_cy,
                           bool prefer_lower_cy, bool vertical_valid,
                           const std::function<bool(glm::ivec3)> &missing_mesh,
                           size_t keep_front, float forward_bias_k,
                           glm::vec2 forward_xz, int focus_radius_for_tail)
{
  const size_t count = static_cast<size_t>(end - begin);
  if (count < 2 || keep_front == 0)
  {
    return;
  }
  auto less = MakeDistanceKeyLess(focus_ground_chunk, preferred_cy,
                                  prefer_lower_cy, vertical_valid, missing_mesh,
                                  forward_bias_k, forward_xz,
                                  focus_radius_for_tail);
  if (keep_front >= count)
  {
    std::stable_sort(begin, end, less);
    return;
  }
  std::partial_sort(begin,
                    begin + static_cast<std::ptrdiff_t>(keep_front), end, less);
}

void PartialSortQueue(std::vector<glm::ivec3> &q, glm::ivec3 focus_ground_chunk,
                      int preferred_cy, bool prefer_lower_cy,
                      bool vertical_valid,
                      const std::function<bool(glm::ivec3)> &missing_mesh,
                      size_t keep_front, float forward_bias_k,
                      glm::vec2 forward_xz, int focus_radius_for_tail)
{
  PartialSortQueueRange(q.begin(), q.end(), focus_ground_chunk, preferred_cy,
                        prefer_lower_cy, vertical_valid, missing_mesh,
                        keep_front, forward_bias_k, forward_xz,
                        focus_radius_for_tail);
}

} // namespace

std::pair<UChunkDirtySet::AgeMap::iterator, bool>
UChunkDirtySet::AdmitAge(glm::ivec3 coord)
{
  const auto found = EnqueueFrameByCoord.find(coord);
  if (found != EnqueueFrameByCoord.end())
    return {found, false};
  const auto rank = MeshMaintenanceOrder::Advance(MaintenanceSequence);
  auto entry = EnqueueFrameByCoord.try_emplace(coord, PendingAge{ScheduleFrame, coord, coord});
  MeshMaintenanceOrder::Append(EnqueueFrameByCoord, MaintenanceHead, coord, rank);
  // Advance of the maintenance head must never skip ranking candidates.
  auto &node = entry.first->second;
  node.admission = rank;
  if (EnqueueFrameByCoord.size() == 1)
    OrderingHead = node.orderPrev = node.orderNext = coord;
  else
  {
    auto &head = EnqueueFrameByCoord.at(OrderingHead);
    node.orderPrev = head.orderPrev;
    node.orderNext = OrderingHead;
    EnqueueFrameByCoord.at(node.orderPrev).orderNext = coord;
    head.orderPrev = coord;
  }
  return entry;
}

size_t UChunkDirtySet::ReadOrderingWindow(OrderingWindow &keys)
{
  const auto count = std::min(keys.size(), EnqueueFrameByCoord.size());
  for (size_t i = 0; i < count; ++i)
  {
    keys[i] = OrderingHead;
    OrderingHead = EnqueueFrameByCoord.at(OrderingHead).orderNext;
  }
  return count;
}

void UChunkDirtySet::RetireAge(glm::ivec3 coord)
{
  const auto it = EnqueueFrameByCoord.find(coord);
  if (it == EnqueueFrameByCoord.end())
    return;
  MeshMaintenanceOrder::Unlink(EnqueueFrameByCoord, MaintenanceHead, coord);
  const auto &node = it->second;
  if (node.orderNext != coord)
  {
    EnqueueFrameByCoord.at(node.orderPrev).orderNext = node.orderNext;
    EnqueueFrameByCoord.at(node.orderNext).orderPrev = node.orderPrev;
    if (OrderingHead == coord)
      OrderingHead = node.orderNext;
  }
  RetireAgeVisit(coord, it->second);
  EnqueueFrameByCoord.erase(it);
}

bool UChunkDirtySet::NextMaintenanceCoord(glm::ivec3 &coord)
{
  if (EnqueueFrameByCoord.empty())
    return false;
  coord = MaintenanceHead;
  MeshMaintenanceOrder::Visit(EnqueueFrameByCoord, MaintenanceHead, coord,
                              MeshMaintenanceOrder::Advance(MaintenanceSequence));
  return true;
}

// Keep service visits separate from lane order. Distance ranking, repeated
// promotions and ghost checks must not rotate a waiting item out of reach.
void UChunkDirtySet::RetireAgeVisit(glm::ivec3 coord, PendingAge &node)
{
  using Kind = PendingAge::AgeLane;
  if (node.ageLane == Kind::None)
    return; // admission failed before the owner was linked
  auto &head = node.ageLane == Kind::First ? FirstAgeHead : RemeshAgeHead;
  if (node.ageNext == coord)
    head.reset();
  else
  {
    EnqueueFrameByCoord.at(node.agePrev).ageNext = node.ageNext;
    EnqueueFrameByCoord.at(node.ageNext).agePrev = node.agePrev;
    if (*head == coord)
      head = node.ageNext;
  }
  if (node.ageLane == Kind::First)
  {
    auto &column = ColumnCounts.at(DirtyColumnKey(coord.x, coord.z));
    if (--column.firstCount)
    {
      EnqueueFrameByCoord.at({coord.x, node.columnPrev, coord.z}).columnNext = node.columnNext;
      EnqueueFrameByCoord.at({coord.x, node.columnNext, coord.z}).columnPrev = node.columnPrev;
      if (column.firstY == coord.y)
        column.firstY = node.columnNext;
    }
  }
  node.ageLane = Kind::None;
}

void UChunkDirtySet::AttachAgeVisit(glm::ivec3 coord, PendingAge &node, bool first)
{
  using Kind = PendingAge::AgeLane;
  const auto lane = first ? Kind::First : Kind::Remesh;
  if (node.ageLane == lane)
    return;
  RetireAgeVisit(coord, node);
  auto &head = first ? FirstAgeHead : RemeshAgeHead;
  if (!head)
  {
    head = coord;
    node.agePrev = node.ageNext = coord;
  }
  else
  {
    auto &front = EnqueueFrameByCoord.at(*head);
    node.ageNext = *head;
    node.agePrev = front.agePrev;
    EnqueueFrameByCoord.at(node.agePrev).ageNext = coord;
    front.agePrev = coord;
  }
  if (first)
  {
    auto &column = ColumnCounts.at(DirtyColumnKey(coord.x, coord.z));
    node.consumedBoost = column.boost;
    if (column.firstCount++ == 0)
      column.firstY = node.columnNext = node.columnPrev = coord.y;
    else
    {
      auto &front = EnqueueFrameByCoord.at({coord.x, column.firstY, coord.z});
      node.columnNext = column.firstY;
      node.columnPrev = front.columnPrev;
      EnqueueFrameByCoord.at({coord.x, node.columnPrev, coord.z}).columnNext = coord.y;
      front.columnPrev = coord.y;
    }
  }
  node.ageLane = lane;
}

// The vectors are presentation buffers. Keep their size and allocation
// in sync with admissions, without moving a suffix on every retirement.
void UChunkDirtySet::LinkLane(glm::ivec3 coord, bool first)
{
  auto &lane = first ? FirstOrder : RemeshOrder;
  auto &node = EnqueueFrameByCoord.at(coord);
  AttachAgeVisit(coord, node, first);
  lane.stale = true;
  auto before = lane.head;
  bool prepend = first;
  if (!first && PriorityRemeshSet.count(coord))
  {
    const bool ray = ScreenRayRemeshSet.count(coord) != 0;
    const auto &tail = ray ? RayTail : PriorityTail;
    prepend = !tail;
    if (tail)
      before = EnqueueFrameByCoord.at(*tail).laneNext;
    if (!ray || PriorityTail == RayTail)
      PriorityTail = coord;
    if (ray)
      RayTail = coord;
  }
  if (!lane.count)
  {
    lane.head = node.lanePrev = node.laneNext = coord;
    ++lane.count;
    return;
  }
  auto &right = EnqueueFrameByCoord.at(before);
  node.lanePrev = right.lanePrev;
  node.laneNext = before;
  EnqueueFrameByCoord.at(node.lanePrev).laneNext = coord;
  right.lanePrev = coord;
  if (prepend)
    lane.head = coord;
  ++lane.count;
}

void UChunkDirtySet::UnlinkLane(glm::ivec3 coord, bool first)
{
  auto &lane = first ? FirstOrder : RemeshOrder;
  const auto &node = EnqueueFrameByCoord.at(coord);
  if (!first)
  {
    // Membership flags may already reflect the destination lane.
    // The old head and tails still describe the linked order.
    auto retire = [&](std::optional<glm::ivec3> &tail)
    {
      if (tail && *tail == coord)
      {
        if (lane.head == coord)
          tail.reset();
        else
          tail = node.lanePrev;
      }
    };
    retire(RayTail);
    retire(PriorityTail);
  }
  if (--lane.count)
  {
    EnqueueFrameByCoord.at(node.lanePrev).laneNext = node.laneNext;
    EnqueueFrameByCoord.at(node.laneNext).lanePrev = node.lanePrev;
    if (lane.head == coord)
      lane.head = node.laneNext;
  }
  lane.stale = true;
}

void UChunkDirtySet::RefreshLane(bool first) const
{
  const auto &lane = first ? FirstOrder : RemeshOrder;
  if (!lane.stale)
    return;
  auto current = lane.head;
  for (auto &slot : first ? FirstMeshQ : RemeshQ)
  {
    slot = current;
    current = EnqueueFrameByCoord.at(current).laneNext;
  }
  lane.stale = false;
}

void UChunkDirtySet::PublishLane(bool first)
{
  auto &lane = first ? FirstOrder : RemeshOrder;
  const auto &view = first ? FirstMeshQ : RemeshQ;
  if (view.empty())
    return;
  if (!first)
  {
    if (PriorityTail)
      PriorityTail = view[PriorityRemeshSet.size() - 1];
    if (RayTail)
      RayTail = view[ScreenRayRemeshSet.size() - 1];
  }
  lane.head = view.front();
  // One lookup per sorted key. The vector already supplies both neighbours.
  for (size_t i = 0; i < view.size(); ++i)
  {
    auto &node = EnqueueFrameByCoord.at(view[i]);
    node.lanePrev = i ? view[i - 1] : view.back();
    node.laneNext = i + 1 < view.size() ? view[i + 1] : view.front();
  }
  lane.stale = false;
}

void UChunkDirtySet::EnsureUnified() const
{
  if (!UnifiedDirty)
  {
    return;
  }
  RefreshLane(true);
  RefreshLane(false);
  Queue.clear();
  Queue.reserve(FirstMeshQ.size() + RemeshQ.size());
  Queue.insert(Queue.end(), FirstMeshQ.begin(), FirstMeshQ.end());
  Queue.insert(Queue.end(), RemeshQ.begin(), RemeshQ.end());
  UnifiedDirty = false;
}

void UChunkDirtySet::NoteColumnAdd(glm::ivec3 coord)
{
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(coord.x))
                        << 32) |
                       static_cast<uint32_t>(coord.z);
  ++ColumnCounts[key].count;
}

void UChunkDirtySet::NoteColumnRemove(glm::ivec3 coord)
{
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(coord.x))
                        << 32) |
                       static_cast<uint32_t>(coord.z);
  const auto it = ColumnCounts.find(key);
  if (it == ColumnCounts.end())
  {
    return;
  }
  if (--it->second.count <= 0)
  {
    ColumnCounts.erase(it);
  }
}

int UChunkDirtySet::CountWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                int radius_chunks) const
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  int count = 0;
  // Clip before packing. A wide radius on a sparse world should only
  // visit occupied columns, even when the radius is INT_MAX.
  const auto low = [&](int c) { return std::max<int64_t>(INT_MIN, int64_t(c)-radius_chunks); };
  const auto high = [&](int c) { return std::min<int64_t>(INT_MAX, int64_t(c)+radius_chunks); };
  const auto x0=low(center_chunk.x), x1=high(center_chunk.x);
  const auto z0=low(center_chunk.z), z1=high(center_chunk.z);
  const uint64_t area=uint64_t(x1-x0+1)*uint64_t(z1-z0+1);
  if (area > ColumnCounts.size())
  {
    const auto axis=[](uint32_t bits) -> int64_t {
      return bits<=INT_MAX ? int64_t(bits) : int64_t(bits)-(int64_t{1}<<32);
    };
    for (const auto &[key, n] : ColumnCounts)
    {
      const auto x=axis(uint32_t(key>>32)), z=axis(uint32_t(key));
      if (x>=x0 && x<=x1 && z>=z0 && z<=z1) count+=n.count;
    }
    return count;
  }
  for (auto x=x0; x<=x1; ++x)
    for (auto z=z0; z<=z1; ++z)
    {
      const uint64_t key=(uint64_t(uint32_t(x))<<32) | uint32_t(z);
      const auto it=ColumnCounts.find(key);
      if (it!=ColumnCounts.end()) count+=it->second.count;
    }
  return count;
}

void UChunkDirtySet::MarkDirty(glm::ivec3 coord, bool demote_first_mesh)
{
  const ChunkDirtyIngress::Entry ingress(*this, ChunkDirtyIngress::Remesh, coord);
  const bool was_first_mesh = FirstMeshSet.count(coord) != 0;
  if ((was_first_mesh && !demote_first_mesh) || RemeshSet.count(coord))
  {
    return;
  }
  const bool screen_ray_priority =
      !was_first_mesh && DeferredScreenRayRemeshSet.count(coord) != 0;
  const bool priority = !was_first_mesh &&
      (DeferredPriorityRemeshSet.count(coord) != 0 || screen_ray_priority);
  RemeshQ.push_back(coord);
  bool membership_added = false;
  bool priority_added = false;
  bool screen_ray_added = false;
  bool age_added = false;
  auto age = EnqueueFrameByCoord.end();
  try
  {
    membership_added = RemeshSet.insert(coord).second;
    priority_added = priority && PriorityRemeshSet.insert(coord).second;
    screen_ray_added = screen_ray_priority && ScreenRayRemeshSet.insert(coord).second;
    const auto entry = AdmitAge(coord);
    age = entry.first;
    age_added = entry.second;
    if (!was_first_mesh)
      NoteColumnAdd(coord);
  }
  catch (...)
  {
    if (age_added) RetireAge(coord);
    if (screen_ray_added) ScreenRayRemeshSet.erase(coord);
    if (priority_added) PriorityRemeshSet.erase(coord);
    if (membership_added) RemeshSet.erase(coord);
    RemeshQ.pop_back();
    throw;
  }
  if (was_first_mesh)
  {
    FirstMeshSet.erase(coord);
    ScreenRayFirstMeshSet.erase(coord);
    UnlinkLane(coord, true);
    FirstMeshQ.pop_back();
    age->second.frame = ScheduleFrame;
  }
  LinkLane(coord, false);
  DeferredPriorityRemeshSet.erase(coord);
  DeferredScreenRayRemeshSet.erase(coord);
  InvalidateUnified();
}

void UChunkDirtySet::MarkDirtyPriority(glm::ivec3 coord)
{
  const ChunkDirtyIngress::Entry ingress(*this, ChunkDirtyIngress::First, coord);
  const bool was_remesh = RemeshSet.count(coord) != 0;
  if (FirstMeshSet.count(coord))
  {
    UnlinkLane(coord, true);
  }
  else
  {
    FirstMeshQ.push_back(coord);
    bool membership_added = false;
    bool age_added = false;
    try
    {
      membership_added = FirstMeshSet.insert(coord).second;
      age_added = AdmitAge(coord).second;
      if (!was_remesh)
        NoteColumnAdd(coord);
    }
    catch (...)
    {
      if (age_added) RetireAge(coord);
      if (membership_added) FirstMeshSet.erase(coord);
      FirstMeshQ.pop_back();
      throw;
    }
  }
  DeferredPriorityRemeshSet.erase(coord);
  DeferredScreenRayRemeshSet.erase(coord);
  PriorityRemeshSet.erase(coord);
  ScreenRayRemeshSet.erase(coord);
  if (was_remesh)
  {
    RemeshSet.erase(coord);
    UnlinkLane(coord, false);
    RemeshQ.pop_back();
  }
  LinkLane(coord, true);
  InvalidateUnified();
}

bool UChunkDirtySet::PrioritizeRemesh(glm::ivec3 coord)
{
  const ChunkDirtyIngress::Entry ingress(*this, ChunkDirtyIngress::Priority, coord);
  if (FirstMeshSet.count(coord) > 0)
  {
    DeferredPriorityRemeshSet.erase(coord);
    DeferredScreenRayRemeshSet.erase(coord);
    return false;
  }
  if (RemeshSet.count(coord) == 0)
  {
    // A running build can own the coord while its follow-up is parked in
    // RemeshAfterApply. Keep the priority request until that ticket is enqueued.
    DeferredPriorityRemeshSet.insert(coord);
    return true;
  }
  if (PriorityRemeshSet.count(coord) > 0)
  {
    // Repeated visible demand must not rotate an existing priority item ahead
    // of older repairs or reset the lane's stable order.
    return true;
  }
  PriorityRemeshSet.insert(coord);
  UnlinkLane(coord, false);
  LinkLane(coord, false);
  InvalidateUnified();
  return true;
}

bool UChunkDirtySet::PrioritizeScreenRayFirstMesh(glm::ivec3 coord)
{
  const ChunkDirtyIngress::Entry ingress(*this, ChunkDirtyIngress::FirstRay, coord);
  if (FirstMeshSet.count(coord) == 0)
    return false;
  ScreenRayFirstMeshSet.insert(coord);
  return true;
}

bool UChunkDirtySet::PrioritizeScreenRayRemesh(glm::ivec3 coord)
{
  const ChunkDirtyIngress::Entry ingress(*this, ChunkDirtyIngress::RemeshRay, coord);
  if (FirstMeshSet.count(coord) > 0)
  {
    DeferredPriorityRemeshSet.erase(coord);
    DeferredScreenRayRemeshSet.erase(coord);
    return false;
  }
  if (RemeshSet.count(coord) == 0)
  {
    // The active build/RAA owns the follow-up. Transfer the ray urgency with
    // that concrete deferred ticket when MarkDirty enqueues it.
    PinRayPair(DeferredPriorityRemeshSet, DeferredScreenRayRemeshSet, coord);
    return true;
  }
  if (ScreenRayRemeshSet.count(coord) > 0)
  {
    // Keep one successor pin while this ticket is owned by the queue. If the
    // queue item is consumed before a later face-debt invalidation, that next
    // Dirty ticket must inherit the exact screen-ray witness.
    PinRayPair(DeferredPriorityRemeshSet, DeferredScreenRayRemeshSet, coord);
    return true;
  }
  const bool added = PriorityRemeshSet.insert(coord).second;
  try
  {
    ScreenRayRemeshSet.insert(coord);
    PinRayPair(DeferredPriorityRemeshSet, DeferredScreenRayRemeshSet, coord);
  }
  catch (...)
  {
    // Existing ray owners took the early return above.
    ScreenRayRemeshSet.erase(coord);
    if (added)
      PriorityRemeshSet.erase(coord);
    throw;
  }
  UnlinkLane(coord, false);
  LinkLane(coord, false);
  InvalidateUnified();
  return true;
}

void UChunkDirtySet::ClearDeferredScreenRayRemesh(glm::ivec3 coord)
{
  if (DeferredScreenRayRemeshSet.erase(coord) > 0)
  {
    DeferredPriorityRemeshSet.erase(coord);
  }
}

void UChunkDirtySet::Erase(glm::ivec3 coord)
{
  ScreenRayFirstMeshSet.erase(coord);
  DeferredPriorityRemeshSet.erase(coord);
  DeferredScreenRayRemeshSet.erase(coord);
  bool erased = false;
  if (FirstMeshSet.erase(coord) > 0)
  {
    UnlinkLane(coord, true);
    FirstMeshQ.pop_back();
    erased = true;
  }
  if (RemeshSet.erase(coord) > 0)
  {
    UnlinkLane(coord, false);
    RemeshQ.pop_back();
    erased = true;
  }
  PriorityRemeshSet.erase(coord);
  ScreenRayRemeshSet.erase(coord);
  if (erased)
  {
    RetireAge(coord);
    NoteColumnRemove(coord);
    InvalidateUnified();
  }
}

void UChunkDirtySet::Clear()
{
  FirstAgeHead.reset();
  RemeshAgeHead.reset();
  FirstOrder = {};
  RemeshOrder = {};
  RayTail.reset();
  PriorityTail.reset();
  FirstMeshQ.clear();
  RemeshQ.clear();
  FirstMeshSet.clear();
  ScreenRayFirstMeshSet.clear();
  RemeshSet.clear();
  PriorityRemeshSet.clear();
  ScreenRayRemeshSet.clear();
  DeferredPriorityRemeshSet.clear();
  DeferredScreenRayRemeshSet.clear();
  EnqueueFrameByCoord.clear();
  Queue.clear();
  ColumnCounts.clear();
  UnifiedDirty = false;
}

UChunkDirtySet::PendingIterator &UChunkDirtySet::PendingIterator::operator++()
{
  const auto &lane = first ? owner->FirstOrder : owner->RemeshOrder;
  const auto next = owner->EnqueueFrameByCoord.at(key).laneNext;
  if (next != lane.head)
    key = next;
  else if (first && includeRemesh && owner->RemeshOrder.count)
  {
    key = owner->RemeshOrder.head;
    first = false;
  }
  else
    owner = nullptr;
  return *this;
}

UChunkDirtySet::PendingRange UChunkDirtySet::Pending() const
{
  if (empty())
    return {{}, 0};
  const bool first = FirstOrder.count != 0;
  return {PendingIterator(this, first ? FirstOrder.head : RemeshOrder.head, first, true), GetCount()};
}

UChunkDirtySet::PendingRange UChunkDirtySet::PendingLane(bool first) const
{
  const auto &lane = first ? FirstOrder : RemeshOrder;
  if (!lane.count)
    return {{}, 0};
  return {PendingIterator(this, lane.head, first, false), lane.count};
}

UChunkDirtySet::PendingIterator UChunkDirtySet::FindPending(glm::ivec3 key) const
{
  return Contains(key) ? PendingIterator(this, key, IsFirstMesh(key), true) : PendingIterator{};
}

bool UChunkDirtySet::SyncCurrent(bool first, SyncTicket ticket) const
{
  if (!ticket.admission)
    return false;
  const auto it = EnqueueFrameByCoord.find(ticket.coord);
  return it != EnqueueFrameByCoord.end() && it->second.admission == ticket.admission &&
         (it->second.ageLane == PendingAge::AgeLane::First) == first;
}

UChunkDirtySet::SyncTicket UChunkDirtySet::SyncStart(bool first, SyncTicket resume) const
{
  const auto &lane = first ? FirstOrder : RemeshOrder;
  if (!lane.count)
    return {};
  if (SyncCurrent(first, resume))
    return resume;
  return {lane.head, EnqueueFrameByCoord.at(lane.head).admission};
}

UChunkDirtySet::SyncTicket UChunkDirtySet::SyncNext(SyncTicket current) const
{
  const auto it = EnqueueFrameByCoord.find(current.coord);
  if (it == EnqueueFrameByCoord.end() || it->second.admission != current.admission)
    return {};
  const auto next = it->second.laneNext;
  return {next, EnqueueFrameByCoord.at(next).admission};
}

UChunkDirtySet::PendingIterator UChunkDirtySet::RemoveAt(PendingIterator it)
{
  const auto coord = *it;
  ++it;
  ConsumePending(coord);
  InvalidateUnified();
  return it;
}

UChunkDirtySet::iterator UChunkDirtySet::RemoveAt(iterator it)
{
  EnsureUnified();
  ConsumePending(*it);
  return Queue.erase(it);
}

void UChunkDirtySet::ConsumePending(glm::ivec3 coord)
{
  ScreenRayFirstMeshSet.erase(coord);
  const bool preserve_screen_ray_successor =
      ScreenRayRemeshSet.count(coord) > 0;
  if (preserve_screen_ray_successor)
  {
    PinRayPair(DeferredPriorityRemeshSet, DeferredScreenRayRemeshSet, coord);
  }
  else
  {
    DeferredPriorityRemeshSet.erase(coord);
    DeferredScreenRayRemeshSet.erase(coord);
  }
  // Erase from owning queue without Invalidate mid-erase of unified.
  if (FirstMeshSet.erase(coord) > 0)
  {
    UnlinkLane(coord, true);
    FirstMeshQ.pop_back();
  }
  if (RemeshSet.erase(coord) > 0)
  {
    UnlinkLane(coord, false);
    RemeshQ.pop_back();
  }
  PriorityRemeshSet.erase(coord);
  ScreenRayRemeshSet.erase(coord);
  RetireAge(coord);
  NoteColumnRemove(coord);
}

// Rank only the rotating window, the currently competitive heads and
// the two columns with an explicit one-sort boost. The authoritative lanes
// stay intact until every potentially throwing visibility query has finished.
size_t UChunkDirtySet::RankLargeQueue(
    const Ranking &p, const std::function<bool(glm::ivec3)> &missing)
{
  struct Candidate
  {
    glm::ivec3 key;
    size_t position;
    bool first, absent, boosted, approach, outside;
    float distance;
  };
  std::array<Candidate, RankingLimit> work;
  size_t count = 0;
  auto add = [&](glm::ivec3 key)
  {
    if (PriorityRemeshSet.count(key))
      return;
    work[count] = {key, count, IsFirstMesh(key), false, false, false, false, 0};
    ++count;
  };
  auto front = [&](glm::ivec3 current, size_t length)
  {
    for (size_t i = 0; i < std::min(length, RankingFront); ++i)
    {
      add(current);
      current = EnqueueFrameByCoord.at(current).laneNext;
    }
  };
  front(FirstOrder.head, FirstOrder.count);
  front(PriorityTail ? EnqueueFrameByCoord.at(*PriorityTail).laneNext : RemeshOrder.head,
        RemeshOrder.count - PriorityRemeshSet.size());
  // Prepare the next cursor locally. A rejected visibility query must
  // retry the same candidates instead of spending their turn.
  OrderingWindow window;
  const auto savedHead = OrderingHead;
  const auto visits = ReadOrderingWindow(window);
  const auto nextWindow = OrderingHead;
  OrderingHead = savedHead;
  for (size_t i = 0; i < visits; ++i)
    add(window[i]);

  // Probe real pending slices, independent of world height or camera Y.
  // Keep the cursors unchanged until every missing-mesh query succeeds.
  struct Boost
  {
    ColumnState *column{};
    int next{};
  };
  std::array<Boost, 2> boosts{};
  size_t boostCount = 0;
  if (p.focused && p.relit)
  {
    for (const auto column : {glm::ivec2(p.focus.x, p.focus.z), p.column})
    {
      if (!ShouldFirstMeshSortBoost(ChunkRepairHorizontalDistance(column, {p.focus.x, p.focus.z}),
                                    column == p.column, p.relitRadius))
        continue;
      auto found = ColumnCounts.find(DirtyColumnKey(column.x, column.y));
      if (found == ColumnCounts.end() || !found->second.firstCount ||
          (boostCount && boosts[0].column == &found->second))
        continue;
      auto &state = found->second;
      auto y = state.firstY;
      for (size_t i = 0; i < std::min(state.firstCount, RankingFront); ++i)
      {
        const glm::ivec3 key(column.x, y, column.y);
        add(key);
        y = EnqueueFrameByCoord.at(key).columnNext;
      }
      boosts[boostCount++] = {&state, y};
    }
  }
  auto end = work.begin() + static_cast<std::ptrdiff_t>(count);
  std::sort(work.begin(), end, [](const Candidate &a, const Candidate &b)
  {
    if (a.key.x != b.key.x) return a.key.x < b.key.x;
    if (a.key.y != b.key.y) return a.key.y < b.key.y;
    if (a.key.z != b.key.z) return a.key.z < b.key.z;
    return a.position < b.position;
  });
  end = std::unique(work.begin(), end, [](const Candidate &a, const Candidate &b)
                    { return a.key == b.key; });
  const float length = glm::length(p.forward);
  for (auto it = work.begin(); it != end; ++it)
  {
    auto &c = *it;
    c.absent = missing(c.key);
    if (!p.focused)
      continue;
    const auto h = HorizDist(c.key, p.focus);
    c.outside = !c.absent && p.radius >= 0 && h > p.radius;
    c.distance = EffectiveHorizDist(c.key, p.focus, p.bias, p.forward);
    if (!c.first)
      continue;
    const auto &column = ColumnCounts.at(DirtyColumnKey(c.key.x, c.key.z));
    const bool pending = EnqueueFrameByCoord.at(c.key).consumedBoost != column.boost;
    c.boosted = (pending && h <= p.relitRadius) ||
        (p.relit && ShouldFirstMeshSortBoost(
            h, c.key.x == p.column.x && c.key.z == p.column.y, p.relitRadius));
    if (length >= 0.01f && p.approachRadius > p.nearRadius)
    {
      const glm::vec2 delta(float(int64_t(c.key.x) - p.focus.x),
                            float(int64_t(c.key.z) - p.focus.z));
      c.approach = h <= p.nearRadius ||
          (h <= p.approachRadius && ChunkRepairAxisDistance(c.key.y, p.focus.y) <= 3 &&
           glm::dot(delta, p.forward) >= 0.5f * glm::length(delta) * length);
    }
  }
  std::sort(work.begin(), end, [&](const Candidate &a, const Candidate &b)
  {
    if (a.first != b.first) return a.first;
    if (a.boosted != b.boosted) return a.boosted;
    if (a.approach != b.approach) return a.approach;
    if (a.absent != b.absent) return a.absent;
    if (a.outside != b.outside) return !a.outside;
    if (a.distance != b.distance) return a.distance < b.distance;
    if (p.focused && p.vertical)
    {
      if (p.lower && a.key.y != b.key.y) return a.key.y < b.key.y;
      const auto da = ChunkRepairAxisDistance(a.key.y, p.preferred);
      const auto db = ChunkRepairAxisDistance(b.key.y, p.preferred);
      if (da != db) return da < db;
    }
    return a.position < b.position;
  });

  OrderingHead = nextWindow;
  // Outstanding slices beyond the front receive the same one-shot boost
  // on fair selection. A fresh admission records the current epoch.
  for (size_t i = 0; i < boostCount; ++i)
  {
    auto &column = *boosts[i].column;
    column.firstY = boosts[i].next;
    ++column.boost;
  }
  // Reverse insertion preserves sorted order. No priority remesh is moved.
  for (auto it = end; it != work.begin();)
  {
    const auto &c = *--it;
    if (c.first)
      EnqueueFrameByCoord.at(c.key).consumedBoost = ColumnCounts.at(DirtyColumnKey(c.key.x, c.key.z)).boost;
    auto &lane = c.first ? FirstOrder : RemeshOrder;
    const bool pinned = !c.first && PriorityTail.has_value();
    const auto before = pinned ? EnqueueFrameByCoord.at(*PriorityTail).laneNext : lane.head;
    if (c.key == before)
      continue;
    UnlinkLane(c.key, c.first);
    auto &node = EnqueueFrameByCoord.at(c.key);
    auto &right = EnqueueFrameByCoord.at(before);
    node.lanePrev = right.lanePrev;
    node.laneNext = before;
    EnqueueFrameByCoord.at(node.lanePrev).laneNext = c.key;
    right.lanePrev = c.key;
    if (!pinned)
      lane.head = c.key;
    ++lane.count;
  }
  InvalidateUnified();
  return static_cast<size_t>(end - work.begin());
}

void UChunkDirtySet::SortByDistanceKey(
    glm::ivec3 focus_ground_chunk, int preferred_cy, bool prefer_lower_cy,
    bool vertical_valid,
    const std::function<bool(glm::ivec3)> &missing_mesh, float forward_bias_k,
    glm::vec2 forward_xz, int focus_radius_for_tail)
{
  RefreshLane(true);
  RefreshLane(false);
  SortQueue(FirstMeshQ, focus_ground_chunk, preferred_cy, prefer_lower_cy,
            vertical_valid, missing_mesh, forward_bias_k, forward_xz,
            focus_radius_for_tail);
  const auto priority_end = RemeshQ.begin() + static_cast<std::ptrdiff_t>(PriorityRemeshSet.size());
  // Keep exact pixel-hit repairs in a stable head lane. Distance sorting the
  // entire RemeshQ used to move a just-promoted screen witness behind dozens
  // of unrelated priority entries before the renderer sampled that frame.
  SortQueueRange(priority_end, RemeshQ.end(), focus_ground_chunk,
                 preferred_cy, prefer_lower_cy, vertical_valid, missing_mesh,
                 forward_bias_k, forward_xz, focus_radius_for_tail);
  PublishLane(true);
  PublishLane(false);
  InvalidateUnified();
}

void UChunkDirtySet::BoostJustRelitNear(glm::ivec3 focus_ground_chunk,
                                        glm::ivec2 relit_xz, int max_horiz)
{
  RefreshLane(true);
  if (FirstMeshQ.size() < 2)
  {
    return;
  }
  auto boosted = [&](const glm::ivec3 &c)
  {
    const auto h = HorizDist(c, focus_ground_chunk);
    const bool just = c.x == relit_xz.x && c.z == relit_xz.y;
    return ShouldFirstMeshSortBoost(h, just, max_horiz);
  };
  std::stable_partition(FirstMeshQ.begin(), FirstMeshQ.end(), boosted);
  PublishLane(true);
  InvalidateUnified();
}

void UChunkDirtySet::BoostForwardApproachFirstMesh(
    glm::ivec3 focus_ground_chunk, glm::vec2 forward_xz, int near_horiz,
    int max_approach_horiz, int max_vertical_delta,
    size_t distance_sorted_prefix, int preferred_cy, bool prefer_lower_cy,
    bool vertical_valid, float forward_bias_k)
{
  RefreshLane(true);
  if (FirstMeshQ.size() < 2 || max_approach_horiz <= near_horiz)
  {
    return;
  }
  const float forward_len =
      std::sqrt(forward_xz.x * forward_xz.x + forward_xz.y * forward_xz.y);
  if (forward_len < 0.01f)
  {
    return;
  }
  const float forward_x = forward_xz.x / forward_len;
  const float forward_z = forward_xz.y / forward_len;
  const int near_limit = std::max(0, near_horiz);
  const int approach_limit = std::max(near_limit, max_approach_horiz);
  const int vertical_limit = std::max(0, max_vertical_delta);
  const auto forward_dot = [&](const glm::ivec3 &coord)
  {
    const float dx = static_cast<float>(int64_t(coord.x) - focus_ground_chunk.x);
    const float dz = static_cast<float>(int64_t(coord.z) - focus_ground_chunk.z);
    const float distance = std::sqrt(dx * dx + dz * dz);
    if (distance < 0.01f)
    {
      return 1.0f;
    }
    return (dx * forward_x + dz * forward_z) / distance;
  };
  const auto priority_band = [&](const glm::ivec3 &coord)
  {
    const auto horiz = HorizDist(coord, focus_ground_chunk);
    const auto vertical = ChunkRepairAxisDistance(coord.y, focus_ground_chunk.y);
    if (horiz <= near_limit && vertical <= vertical_limit)
    {
      return 0; // near-FOV work in the camera's active vertical band
    }
    if (horiz > near_limit && horiz <= approach_limit &&
        vertical <= vertical_limit && forward_dot(coord) >= 0.5f)
    {
      return 1; // visible approach work just outside the near ring
    }
    if (horiz <= near_limit)
    {
      return 2; // nearby but vertically outside the camera band
    }
    return 3;
  };
  const auto in_approach_sector = [&](const glm::ivec3 &coord)
  { return priority_band(coord) < 3; };
  const auto always_missing = [](glm::ivec3) { return true; };
  const auto distance_less = MakeDistanceKeyLess(
      focus_ground_chunk, preferred_cy, prefer_lower_cy, vertical_valid,
      std::function<bool(glm::ivec3)>(always_missing), forward_bias_k,
      forward_xz, -1);
  const auto sorted_suffix_less = [&](const glm::ivec3 &a,
                                      const glm::ivec3 &b)
  {
    const int band_a = priority_band(a);
    const int band_b = priority_band(b);
    if (band_a != band_b)
    {
      return band_a < band_b;
    }
    if (distance_less(a, b))
    {
      return true;
    }
    if (distance_less(b, a))
    {
      return false;
    }
    const uint64_t age_a = GetEnqueueAgeFrames(a);
    const uint64_t age_b = GetEnqueueAgeFrames(b);
    if (age_a != age_b)
    {
      return age_a > age_b;
    }
    if (a.x != b.x)
    {
      return a.x < b.x;
    }
    if (a.y != b.y)
    {
      return a.y < b.y;
    }
    return a.z < b.z;
  };

  // Keep the camera-distance prefix intact: PartialSortByDistanceKey already
  // ranked it with the forward bias and preferred vertical band. Only promote
  // and reorder approach candidates from the unspecified suffix.
  const size_t prefix_count =
      std::min(distance_sorted_prefix, FirstMeshQ.size());
  if (prefix_count == FirstMeshQ.size())
  {
    std::stable_partition(FirstMeshQ.begin(), FirstMeshQ.end(),
                          in_approach_sector);
  }
  else
  {
    const auto prefix_end =
        FirstMeshQ.begin() + static_cast<std::ptrdiff_t>(prefix_count);
    const auto prefix_approach_end = std::stable_partition(
        FirstMeshQ.begin(), prefix_end, in_approach_sector);
    const auto suffix_approach_end = std::stable_partition(
        prefix_end, FirstMeshQ.end(), in_approach_sector);
    std::stable_sort(prefix_end, suffix_approach_end, sorted_suffix_less);
    std::rotate(prefix_approach_end, prefix_end, suffix_approach_end);
  }
  PublishLane(true);
  InvalidateUnified();
}

void UChunkDirtySet::PartialSortByDistanceKey(
    glm::ivec3 focus_ground_chunk, int preferred_cy, bool prefer_lower_cy,
    bool vertical_valid,
    const std::function<bool(glm::ivec3)> &missing_mesh, size_t keep_front,
    float forward_bias_k, glm::vec2 forward_xz, int focus_radius_for_tail)
{
  RefreshLane(true);
  RefreshLane(false);
  // Split keep_front across queues: prefer FirstMesh front.
  const size_t fm_front =
      std::min(keep_front, FirstMeshQ.empty() ? size_t{0} : FirstMeshQ.size());
  const size_t rem_front =
      keep_front > fm_front ? keep_front - fm_front : size_t{0};
  PartialSortQueue(FirstMeshQ, focus_ground_chunk, preferred_cy, prefer_lower_cy,
                   vertical_valid, missing_mesh, fm_front, forward_bias_k,
                   forward_xz, focus_radius_for_tail);
  const auto priority_end = RemeshQ.begin() + static_cast<std::ptrdiff_t>(PriorityRemeshSet.size());
  const size_t priority_count =
      static_cast<size_t>(priority_end - RemeshQ.begin());
  const size_t ordinary_keep_front =
      rem_front > priority_count ? rem_front - priority_count : 0;
  PartialSortQueueRange(priority_end, RemeshQ.end(), focus_ground_chunk,
                        preferred_cy, prefer_lower_cy, vertical_valid,
                        missing_mesh, ordinary_keep_front, forward_bias_k,
                        forward_xz, focus_radius_for_tail);
  PublishLane(true);
  PublishLane(false);
  InvalidateUnified();
}

void UChunkDirtySet::PrioritizeNearHorizontal(glm::ivec3 focus_ground_chunk,
                                              int radius_chunks)
{
  (void)radius_chunks;
  SortByDistanceKey(focus_ground_chunk, 0, false, false, {});
}

// The large-lane path promotes one overdue ticket without sorting or
// materializing the lane. Preserve the existing head on equal age.
void UChunkDirtySet::PromoteOverdue(bool first, glm::ivec3 focus, int radius, uint64_t minimum)
{
  auto &lane = first ? FirstOrder : RemeshOrder;
  auto &cursor = first ? FirstAgeHead : RemeshAgeHead;
  const bool pinned = !first && RayTail.has_value();
  const auto front = pinned ? EnqueueFrameByCoord.at(*RayTail).laneNext : lane.head;
  const auto tail = first ? EnqueueFrameByCoord.at(lane.head).lanePrev : *PriorityTail;
  auto selected = front;
  std::optional<uint64_t> oldest;
  const auto consider = [&](glm::ivec3 key, const PendingAge &candidate)
  {
    if (!first && (!PriorityRemeshSet.count(key) || ScreenRayRemeshSet.count(key)))
      return;
    if (ScheduleFrame < candidate.frame || ScheduleFrame - candidate.frame < minimum ||
        (oldest && *oldest <= candidate.frame) || HorizDist(key, focus) > std::max(radius, 0))
      return;
    selected = key;
    oldest = candidate.frame;
  };
  consider(front, EnqueueFrameByCoord.at(front));
  for (size_t i = 0; i < OrderingVisits; ++i)
  {
    const auto key = *cursor;
    const auto &node = EnqueueFrameByCoord.at(key);
    cursor = node.ageNext;
    consider(key, node);
  }
  consider(tail, EnqueueFrameByCoord.at(tail));
  if (selected == front)
    return;

  // Moving the old priority tail first retires that boundary. The prefix
  // has at least two non-ray entries so its predecessor remains its tail.
  UnlinkLane(selected, first);
  auto &node = EnqueueFrameByCoord.at(selected);
  auto &right = EnqueueFrameByCoord.at(front);
  node.lanePrev = right.lanePrev;
  node.laneNext = front;
  EnqueueFrameByCoord.at(node.lanePrev).laneNext = selected;
  right.lanePrev = selected;
  if (!pinned)
    lane.head = selected;
  ++lane.count;
  InvalidateUnified();
}

void UChunkDirtySet::PrioritizeAgedNearHorizontal(
    glm::ivec3 focus_ground_chunk, int radius_chunks,
    uint64_t minimum_age_frames)
{
  if (FirstOrder.count > OrderingVisits)
  {
    PromoteOverdue(true, focus_ground_chunk, radius_chunks, minimum_age_frames);
    return;
  }
  RefreshLane(true);
  const int radius = std::max(0, radius_chunks);
  const auto is_overdue_in_focus = [&](glm::ivec3 coord)
  {
    const auto it = EnqueueFrameByCoord.find(coord);
    if (it == EnqueueFrameByCoord.end())
    {
      return false;
    }
    const uint64_t age = ScheduleFrame >= it->second.frame
                             ? ScheduleFrame - it->second.frame
                             : 0;
    return age >= minimum_age_frames &&
           HorizDist(coord, focus_ground_chunk) <= radius;
  };
  const auto enqueue_frame = [&](glm::ivec3 coord)
  {
    const auto it = EnqueueFrameByCoord.find(coord);
    return it == EnqueueFrameByCoord.end() ? ScheduleFrame : it->second.frame;
  };
  auto less = [&](const glm::ivec3 &a, const glm::ivec3 &b)
  {
    const bool a_overdue = is_overdue_in_focus(a);
    const bool b_overdue = is_overdue_in_focus(b);
    if (a_overdue != b_overdue)
    {
      return a_overdue;
    }
    if (!a_overdue)
    {
      // Preserve the queue's existing camera-forward and preferred-Y order.
      // It was established by SortByDistanceKey; sorting these entries again
      // by horizontal distance alone erases both priorities under hole load.
      return false;
    }
    // Age takes precedence across the bounded focus region so continuous near
    // arrivals cannot starve older FirstMesh work farther along the route.
    return enqueue_frame(a) < enqueue_frame(b);
  };
  if (FirstMeshQ.size() > 1)
  {
    std::stable_sort(FirstMeshQ.begin(), FirstMeshQ.end(), less);
  }
  PublishLane(true);
  InvalidateUnified();
}

void UChunkDirtySet::PrioritizeAgedPriorityRemeshNearHorizontal(
    glm::ivec3 focus_ground_chunk, int radius_chunks,
    uint64_t minimum_age_frames)
{
  const auto rays = ScreenRayRemeshSet.size();
  const auto urgent = PriorityRemeshSet.size();
  if (urgent - rays < 2)
    return;
  if (RemeshOrder.count > OrderingVisits)
  {
    PromoteOverdue(false, focus_ground_chunk, radius_chunks, minimum_age_frames);
    return;
  }
  RefreshLane(false);
  const auto screen_ray_end = RemeshQ.begin() + static_cast<std::ptrdiff_t>(rays);
  const auto priority_end = RemeshQ.begin() + static_cast<std::ptrdiff_t>(urgent);

  const int radius = std::max(0, radius_chunks);
  const auto is_overdue_in_focus = [&](glm::ivec3 coord)
  {
    return GetEnqueueAgeFrames(coord) >= minimum_age_frames &&
           HorizDist(coord, focus_ground_chunk) <= radius;
  };
  const auto older_first = [&](const glm::ivec3 &a, const glm::ivec3 &b)
  {
    const bool a_overdue = is_overdue_in_focus(a);
    const bool b_overdue = is_overdue_in_focus(b);
    if (a_overdue != b_overdue)
    {
      return a_overdue;
    }
    if (!a_overdue)
    {
      // Preserve the existing camera-distance order among other entries.
      return false;
    }
    return GetEnqueueAgeFrames(a) > GetEnqueueAgeFrames(b);
  };
  bool saw_non_overdue = false;
  bool priority_order_is_stale = false;
  uint64_t previous_overdue_age = UINT64_MAX;
  for (auto it = screen_ray_end; it != priority_end; ++it)
  {
    const glm::ivec3 coord = *it;
    if (!is_overdue_in_focus(coord))
    {
      saw_non_overdue = true;
      continue;
    }
    const uint64_t age = GetEnqueueAgeFrames(coord);
    if (saw_non_overdue || age > previous_overdue_age)
    {
      priority_order_is_stale = true;
      break;
    }
    previous_overdue_age = age;
  }
  if (!priority_order_is_stale)
  {
    return;
  }
  std::stable_sort(screen_ray_end, priority_end, older_first);
  PublishLane(false);
  InvalidateUnified();
}

uint64_t UChunkDirtySet::GetEnqueueAgeFrames(glm::ivec3 coord) const
{
  const auto it = EnqueueFrameByCoord.find(coord);
  if (it == EnqueueFrameByCoord.end() || ScheduleFrame < it->second.frame)
  {
    return 0;
  }
  return ScheduleFrame - it->second.frame;
}

void UChunkDirtySet::PrioritizeVerticalCy(glm::ivec3 focus_ground_chunk,
                                          int radius_chunks, int preferred_cy,
                                          bool prefer_lower_cy)
{
  (void)radius_chunks;
  SortByDistanceKey(focus_ground_chunk, preferred_cy, prefer_lower_cy, true,
                    {});
}

void UChunkDirtySet::PrioritizeChunksWithoutMesh(
    const std::function<bool(glm::ivec3)> &missing_mesh)
{
  RefreshLane(true);
  RefreshLane(false);
  if (!missing_mesh)
  {
    return;
  }
  auto by_missing = [&](const glm::ivec3 &a, const glm::ivec3 &b)
  {
    const bool ma = missing_mesh(a);
    const bool mb = missing_mesh(b);
    return ma != mb ? ma : false;
  };
  if (FirstMeshQ.size() >= 2)
  {
    std::stable_sort(FirstMeshQ.begin(), FirstMeshQ.end(), by_missing);
  }
  if (RemeshQ.size() >= 2)
  {
    const auto priority_end = RemeshQ.begin() + static_cast<std::ptrdiff_t>(PriorityRemeshSet.size());
    std::stable_sort(priority_end, RemeshQ.end(), by_missing);
  }
  PublishLane(true);
  PublishLane(false);
  InvalidateUnified();
}

int UChunkDirtySet::MaybeDropFarthest(
    glm::ivec3 focus_ground_chunk, size_t soft_cap, int min_keep_horiz,
    const std::function<bool(glm::ivec3)> &missing_mesh)
{
  if (soft_cap == 0 || GetCount() <= soft_cap)
  {
    return 0;
  }
  int dropped = 0;
  constexpr int kMaxDropPerCall = 4; // A28 T1
  while (GetCount() > soft_cap && dropped < kMaxDropPerCall)
  {
    RefreshLane(false);
    int best_i = -1;
    int64_t best_dist = -1;
    for (size_t i = 0; i < RemeshQ.size(); ++i)
    {
      const glm::ivec3 &c = RemeshQ[i];
      // A priority remesh is an exact visible-light repair admitted after the
      // renderer rejected this slice. Dropping it here would leave its
      // bounded retry ticket alive without a queue owner, creating long gaps
      // before it can be admitted again. Soft-cap only ordinary remesh work.
      if (PriorityRemeshSet.count(c) > 0)
      {
        continue;
      }
      const auto d = HorizDist(c, focus_ground_chunk);
      if (d <= min_keep_horiz)
      {
        continue;
      }
      if (missing_mesh && missing_mesh(c))
      {
        continue;
      }
      if (d > best_dist)
      {
        best_dist = d;
        best_i = static_cast<int>(i);
      }
    }
    if (best_i < 0)
    {
      break;
    }
    const glm::ivec3 victim = RemeshQ[static_cast<size_t>(best_i)];
    Erase(victim);
    ++dropped;
  }
  return dropped;
}

} // namespace cutum
