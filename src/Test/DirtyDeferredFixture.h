#pragma once
#include "Render/Mesh/DirtyDeferredDomain.h"

namespace cutum
{
inline nlohmann::json ChunkMeshCaptureAdmissionTestAccess::DeferredRemesh()
{
  using Domain = DirtyDeferredDomain;
  auto require = [](int line, bool ok) {
    if (!ok) throw std::runtime_error("deferred remesh ownership or storage at " + std::to_string(line));
  };
  auto check = [&](const UChunkDirtySet &dirty, const auto &limit) {
    const auto now = dirty.GetStorageSourceSnapshot();
    require(14, limit && limit->owner == &dirty && now.Complete() &&
            now.heap.requested <= limit->retained);
    for (size_t i = 0; i < now.Count; ++i)
    {
      const auto &a = now.cells[i], &b = limit->cells[i];
      require(19, a.elements <= b.elements && a.capacity <= b.capacity &&
              a.buffer_requested <= b.buffer_requested && a.requested <= b.requested);
    }
  };
  const glm::ivec3 key(0,-3,1);
  auto trial = [&](bool returning, size_t cutoff) {
    auto owner = std::make_unique<UChunkMeshCache>();
    auto &c = *owner;
    auto &q = c.Dirty;
    if (returning) require(28, c.DeferRemeshCoord(key));
    else q.MarkDirty(key);
    const auto limit = Domain::Read(q, c.RemeshDeferredRing_.size(), 1);
    bool accepted = false;
    size_t attempts;
    {
      observation::Scope scope(cutoff);
      if (returning) c.RequeueDeferredRemesh(1);
      else accepted = c.DeferRemeshCoord(key);
      attempts = observation::State.attempts;
    }
    const bool fail = cutoff != SIZE_MAX;
    require(40, observation::State.refusals == size_t(fail));
    check(q, limit);
    auto verify = [&](bool queued) {
      require(43, c.RemeshDeferredRing_.size() == size_t(queued) &&
              c.RemeshDeferredSet_.size() == size_t(queued) &&
              c.IsRemeshDeferred(key) == queued &&
              (!queued || c.RemeshDeferredRing_.front() == key));
    };
    if (returning)
    {
      verify(fail);
      require(51, q.Contains(key) != fail);
      if (fail) c.RequeueDeferredRemesh(1);
      verify(false);
      check(q, limit);
    }
    else
    {
      verify(!fail);
      require(59, accepted != fail && q.Contains(key));
      if (fail) require(60, c.DeferRemeshCoord(key));
      q.Erase(key);
      verify(true);
      c.RequeueDeferredRemesh(1);
      verify(false);
    }
    require(66, q.Contains(key) && q.GetCount() == 1);
    return attempts;
  };
  nlohmann::json prefixes = nlohmann::json::array();
  for (bool returning : {false,true})
  {
    auto count = trial(returning, SIZE_MAX);
    require(73, count > 0);
    for (size_t i=0; i<count; ++i) require(74, trial(returning,i)==i+1);
    prefixes.push_back(count);
  }

  auto owner = std::make_unique<UChunkMeshCache>();
  auto &c = *owner;
  auto &q = c.Dirty;
  auto coord = [&](int i) { return key + glm::ivec3(i,0,0); };
  for (int i=0; i<256; ++i) require(82, c.DeferRemeshCoord(coord(i)));
  q.MarkDirty(coord(256));
  require(84, !c.DeferRemeshCoord(coord(256)) && c.DeferRemeshCoord(key));
  q.MarkDirty(key);
  require(86, q.PrioritizeScreenRayRemesh(key));
  nlohmann::json drains = nlohmann::json::array();
  int done = 0;
  auto drain = [&](int n, bool focus) {
    const int before = 256-done;
    const auto limit = Domain::Read(q, before, n);
    const int expected = std::min(std::max(0,n),std::max(1,before/4));
    const auto pre = q.GetStorageSourceSnapshot();
    using Cell = ChunkDirtyStorageCell;
    require(95, pre.cells[size_t(Cell::DeferredPriority)].elements==1 &&
            pre.cells[size_t(Cell::DeferredScreenRay)].elements==1);
    require(97, limit && limit->coordinates == q.GetCount()+2+expected);
    if (focus) c.BeginHoleQueryFrame(glm::ivec3(17,1,-1));
    else c.RequeueDeferredRemesh(n);
    check(q,limit);
    done += expected;
    require(102, c.RemeshDeferredRing_.size()==256-done && c.GetRemeshDeferredCount()==256-done &&
            q.IsScreenRayRemesh(key) && q.Contains(coord(256)));
    for (int i=0; i<256; ++i)
    {
      require(106, c.IsRemeshDeferred(coord(i)) == (i>=done));
      require(107, q.Contains(coord(i)) == (i==0 || i<done));
      if (i>=done) require(108, c.RemeshDeferredRing_[i-done]==coord(i));
    }
    drains.push_back({before,n,expected,q.GetCount(),limit->coordinates,
                      q.GetStorageSourceSnapshot().heap.requested,limit->retained});
  };
  drain(0,false);
  drain(256,true);
  drain(3,false);
  while (done<256) drain(256,false);
  require(117, q.GetCount()==257);
  return {{"status","PASS_DIRTY_DEFERRED"},{"prefixes",prefixes},{"drains",drains}};
}
}
