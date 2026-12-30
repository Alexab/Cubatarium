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


namespace chunk_dirty_detail
{
bool ShouldFirstMeshSortBoostBridge(int64_t horiz, bool justRelit, int maxHoriz)
{
  return ShouldFirstMeshSortBoost(horiz, justRelit, maxHoriz);
}
} // namespace chunk_dirty_detail
} // namespace cutum
