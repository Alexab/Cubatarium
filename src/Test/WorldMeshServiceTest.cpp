#include "Render/Mesh/DirtyMotionDomain.h"
#include "Render/Mesh/ChunkDirtySet.h"

#include <glm/glm.hpp>
#include <cstdlib>
#include <iostream>

static void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << "world_mesh_service_test: " << message << std::endl;
    std::exit(1);
  }
}

static void TestDirtyMaintenanceOrder(int cap)
{
  cutum::UChunkDirtySet queue;
  for (int i = 0; i < 257; ++i)
    queue.MarkDirty({i, 0, 0});
  queue.AdvanceScheduleFrame();
  queue.MarkDirtyPriority({128, 0, 0});
  Expect(queue.GetEnqueueAgeFrames({128, 0, 0}) == 1, "promotion keeps age");
  auto staged = queue;
  glm::ivec3 coord{};
  for (int pass = 0; pass < 256; ++pass)
  {
    queue.MarkDirty({257 + pass * 2, 0, 0});
    queue.MarkDirty({258 + pass * 2, 0, 0});
    queue.Erase({256, 0, 0});
    queue.MarkDirtyPriority({256, 0, 0});
    for (int j = 0; j < cap; ++j)
    {
      Expect(queue.NextMaintenanceCoord(coord) && queue.Contains(coord), "live maintenance owner");
      const int rank = pass * cap + j;
      if (rank < 256)
        Expect(coord.x == rank, "arrivals and promotions cannot overtake persistent entries");
    }
  }
  for (int i = 0; i < 257; ++i)
  {
    Expect(staged.NextMaintenanceCoord(coord) && coord.x == i, "staged independent order");
    staged.Erase(coord);
  }
  Expect(!staged.NextMaintenanceCoord(coord), "last retirement empties ring");
  queue.Clear();
  Expect(!queue.NextMaintenanceCoord(coord), "world reset clears order");
  queue.MarkDirty({8, 0, 0});
  queue.MarkDirty({9, 0, 0});
  queue.RemoveAt(queue.begin());
  Expect(queue.NextMaintenanceCoord(coord) && coord.x == 9, "retired head advances");
}

static void TestLinkedLaneRetirement()
{
  cutum::UChunkDirtySet dirty;
  for (int i = 0; i < 257; ++i)
    dirty.MarkDirty({i, 0, 0});
  dirty.PrioritizeRemesh({33, 0, 0});
  dirty.PrioritizeScreenRayRemesh({123, 0, 0});
  dirty.MarkDirtyPriority({77, 0, 0});
  dirty.MarkDirtyPriority({99, 0, 0});
  dirty.MarkDirtyPriority({77, 0, 0});
  Expect(dirty.FirstMeshQueue().front().x == 77, "same lane promotion");
  dirty.MarkDirty({77, 0, 0}, true);
  dirty.Erase({0, 0, 0});
  dirty.Erase({256, 0, 0});
  dirty.Erase({50, 0, 0});
  dirty.MarkDirty({50, 0, 0});
  const auto &order = dirty.RemeshQueue();
  Expect(order[0].x == 123 && order[1].x == 33 && order.back().x == 50,
         "priority prefixes and readmission survive middle and tail removal");
  dirty.SortByDistanceKey({10, 0, 0}, 0, false, false, {});
  auto sorted = dirty.RemeshQueue();
  dirty.Erase(sorted[10]);
  sorted.erase(sorted.begin() + 10);
  Expect(dirty.RemeshQueue() == sorted, "unlink preserves sorted successors");
}

static void TestRemeshPrefixBoundaries(int n)
{
  cutum::UChunkDirtySet dirty;
  std::vector<glm::ivec3> rays, priority;
  auto key = [](int x) { return glm::ivec3{x, 0, 0}; };
  auto check = [&](const cutum::UChunkDirtySet &owner) {
    const auto &order = owner.RemeshQueue();
    Expect(order.size() >= rays.size() + priority.size(), "all urgent tickets retained");
    size_t i = 0;
    for (auto k : rays)
      Expect(order[i++] == k && owner.IsScreenRayRemesh(k), "exact screen order");
    for (auto k : priority)
      Expect(order[i++] == k && owner.IsPriorityRemesh(k), "stable repair order");
    for (; i < order.size(); ++i)
      Expect(!owner.IsPriorityRemesh(order[i]), "ordinary suffix");
  };
  for (int i = 0; i < n; ++i)
  {
    auto k = key(i);
    dirty.MarkDirty(k);
    if (i % 3 == 0)
    {
      dirty.PrioritizeScreenRayRemesh(k);
      rays.push_back(k);
    }
    else
    {
      dirty.PrioritizeRemesh(k);
      priority.push_back(k);
    }
  }
  check(dirty);
  auto copy = dirty;
  dirty.Erase(rays.back());
  rays.pop_back();
  auto promote = priority.back();
  priority.pop_back();
  dirty.PrioritizeScreenRayRemesh(promote);
  rays.push_back(promote);
  dirty.MarkDirtyPriority(priority.back());
  priority.pop_back();
  dirty.AdvanceScheduleFrame();
  for (int i = n; i < n + 256; ++i)
  {
    auto k = key(i);
    dirty.MarkDirty(k);
    if (i % 3 == 0)
    {
      dirty.PrioritizeScreenRayRemesh(k);
      rays.push_back(k);
    }
    if (i % 3 == 1)
    {
      dirty.PrioritizeRemesh(k);
      priority.push_back(k);
    }
  }
  check(dirty);
  dirty.SortByDistanceKey(key(0), 0, false, false, {});
  check(dirty);
  dirty.PartialSortByDistanceKey(key(0), 0, false, false, {}, 48);
  check(dirty);
  dirty.PrioritizeChunksWithoutMesh([](glm::ivec3 k) { return k.x % 2 == 0; });
  check(dirty);
  dirty.PrioritizeAgedPriorityRemeshNearHorizontal(key(1), 0, 1);
  check(dirty);
  // Make the last priority ticket the sole overdue in-focus repair.
  // Its old predecessor must become the insertion boundary for new work.
  dirty.AdvanceScheduleFrame();
  const auto overdue = priority.back();
  priority.pop_back();
  priority.insert(priority.begin(), overdue);
  dirty.PrioritizeAgedPriorityRemeshNearHorizontal(overdue, 0, 1);
  check(dirty);
  const auto successor = key(n + 256);
  dirty.MarkDirty(successor);
  dirty.PrioritizeRemesh(successor);
  priority.push_back(successor);
  check(dirty);
  Expect(copy.GetCount() == static_cast<size_t>(n), "copy isolated");
  copy.Clear();
  copy.PrioritizeScreenRayRemesh(key(2));
  copy.MarkDirty(key(2));
  copy.MarkDirty(key(3));
  copy.PrioritizeScreenRayRemesh(key(3));
  Expect(copy.RemeshQueue().front() == key(2), "fresh ray order after reset");
}

static void TestOrderingWindow(int n)
{
  using Queue = cutum::UChunkDirtySet;
  Queue dirty;
  auto key = [](int x) { return glm::ivec3(x, 0, 0); };
  for (int i = 0; i < n; ++i)
    dirty.MarkDirty(key(i));
  auto copy = dirty;
  Queue::OrderingWindow keys;
  std::vector<int> last(n + 512, -1);
  int persistent = 0;
  for (int pass = 0; pass < 256; ++pass)
  {
    dirty.MarkDirty(key(n + 2 * pass));
    dirty.MarkDirty(key(n + 2 * pass + 1));
    dirty.Erase(key(n - 1));
    dirty.MarkDirtyPriority(key(n - 1));
    dirty.MarkDirtyPriority(key(pass % (n - 1)));
    glm::ivec3 point{};
    for (int j = 0; j < (pass % 2 ? 24 : 64); ++j)
      Expect(dirty.NextMaintenanceCoord(point), "interleaved ghost observation");
    const auto count = dirty.ReadOrderingWindow(keys);
    Expect(count == Queue::OrderingVisits, "fixed ranking visits");
    for (size_t j = 0; j < count; ++j)
    {
      const auto x = keys[j].x;
      Expect(dirty.Contains(keys[j]) && last.at(x) != pass, "distinct current candidate");
      if (x < n - 1 && last[x] == -1)
        ++persistent;
      last[x] = pass;
    }
    if ((pass + 1) * Queue::OrderingVisits >= static_cast<size_t>(n))
      Expect(persistent == n - 1, "continuous arrivals cannot hide a persistent candidate");
  }
  Expect(copy.ReadOrderingWindow(keys) == Queue::OrderingVisits && keys.front() == key(0),
         "copy retains independent ordering head");
  copy.Erase(key(256));
  Expect(copy.ReadOrderingWindow(keys) == Queue::OrderingVisits &&
         keys.front() == key(n == 257 ? 0 : 257), "retire next candidate");
  dirty.Clear();
  Expect(!dirty.ReadOrderingWindow(keys), "empty window");
  dirty.MarkDirty(key(0));
  Expect(dirty.ReadOrderingWindow(keys) == 1 && keys.front() == key(0), "singleton window");
}

static void TestLargeRanking(int n)
{
  using Queue = cutum::UChunkDirtySet;
  Queue dirty;
  for (int i = 0; i < n; ++i)
    dirty.MarkDirty({100 + i, 0, 0});
  dirty.PrioritizeRemesh({101, 0, 0});
  dirty.PrioritizeScreenRayRemesh({102, 0, 0});
  dirty.MarkDirtyPriority({2, 0, 0});
  dirty.MarkDirtyPriority({0, 1, 0});
  for (int i = 0; i < 80; ++i)
    dirty.MarkDirtyPriority({-500 - i, 0, 0});
  Queue::Ranking p;
  p.focused = p.relit = true;
  p.column = {2, 0};
  p.relitRadius = 2;
  p.forward = {1, 0};
  p.bias = 2;
  p.nearRadius = 1;
  p.approachRadius = 5;
  size_t probes = 0;
  auto rank = [&] {
    probes = 0;
    const auto count = dirty.RankLargeQueue(p, [&](glm::ivec3) { ++probes; return true; });
    Expect(count == probes && count <= Queue::RankingLimit, "bounded unique missing queries");
  };
  rank();
  Expect(!dirty.GetStorageSourceSnapshot().unified_current, "ranking leaves unified view lazy");
  const auto &fm = dirty.FirstMeshQueue();
  Expect(fm[0].x == 0 && fm[1].x == 2, "underfoot and exact relit outside both heads");
  const auto saved = dirty.RemeshQueue();
  try
  {
    dirty.RankLargeQueue(p, [](glm::ivec3) -> bool { throw std::bad_alloc{}; });
    Expect(false, "predicate must run");
  }
  catch (const std::bad_alloc &) {}
  Expect(dirty.RemeshQueue() == saved && dirty.GetCount() == static_cast<size_t>(n + 82),
         "failed missing query leaves lanes intact");
  p.relit = false;
  dirty.MarkDirtyPriority({-3, 0, 0});
  dirty.MarkDirtyPriority({4, 0, 0});
  dirty.Erase({0, 1, 0});
  dirty.Erase({2, 0, 0});
  rank();
  Expect(dirty.FirstMeshQueue().front().x == 4, "forward approach precedes rear");
  for (int i = 0; i < 256; ++i)
  {
    dirty.MarkDirty({10000 + i, 0, 0});
    p.focused = (i % 2 == 0);
    rank();
  }
  const auto &order = dirty.RemeshQueue();
  Expect(order[0].x == 102 && order[1].x == 101, "ray and priority protected");
  std::vector<int> seen(10256);
  for (auto k : order)
    Expect(++seen.at(k.x) == 1 && dirty.Contains(k), "each remesh linked once");
  Expect(order.size() == static_cast<size_t>(n + 256), "no lost work");
}

static void TestLargeAgePromotion(int n, bool first)
{
  using Queue = cutum::UChunkDirtySet;
  Queue dirty;
  const glm::ivec3 target(0, 0, 0);
  const glm::ivec3 ray(-1, 0, 0);
  const uint64_t minimum = first ? 12 : 30;
  auto admit = [&](glm::ivec3 key) {
    if (first)
      dirty.MarkDirtyPriority(key);
    else
    {
      dirty.MarkDirty(key);
      dirty.PrioritizeRemesh(key);
    }
  };
  if (!first)
  {
    dirty.MarkDirty(ray);
    dirty.PrioritizeScreenRayRemesh(ray);
  }
  for (int i = 1; i <= n; ++i)
    admit({i, 0, 0});
  // Move one ticket into the other lane and back, then coalesce it.
  dirty.MarkDirtyPriority({3, 0, 0});
  dirty.MarkDirty({3, 0, 0}, true);
  admit({3, 0, 0});
  admit(target);
  admit({n+1, 0, 0});
  auto advance = [&] {
    if (first)
      dirty.PrioritizeAgedNearHorizontal(target, 0, minimum);
    else
      dirty.PrioritizeAgedPriorityRemeshNearHorizontal(target, 0, minimum);
  };
  auto served = [&] {
    if (first)
      return dirty.FirstMeshQueue().front() == target;
    Expect(dirty.RemeshQueue().front() == ray, "screen repair stays first");
    return dirty.RemeshQueue()[1] == target;
  };
  for (uint64_t t = 1; t < minimum; ++t)
    dirty.AdvanceScheduleFrame();
  advance();
  Expect(!served(), "no early promotion");
  dirty.AdvanceScheduleFrame();
  const auto initial = dirty.GetCount();
  auto copy = dirty;
  size_t passes = 0;
  while (!served() && passes < (initial + Queue::OrderingVisits - 1) / Queue::OrderingVisits)
  {
    admit({n + 2 + int(passes), 0, 0});
    admit({3, 0, 0});
    glm::ivec3 point{};
    for (int j = 0; j < 64; ++j)
      dirty.NextMaintenanceCoord(point);
    Queue::Ranking policy;
    policy.focused = true;
    policy.focus = {n, 0, 0};
    dirty.RankLargeQueue(policy, [](glm::ivec3) { return true; });
    Expect(!served(), "distance alone cannot satisfy age fixture");
    advance();
    ++passes;
  }
  Expect(served(), "overdue target reaches first usable position under ingress");
  dirty.Erase(target);
  Expect(!dirty.Contains(target) && copy.Contains(target), "age links survive isolated retirement");
  dirty.Clear();
  for (int i = 0; i < 300; ++i)
    admit({i, 0, 0});
  advance();
  Expect(dirty.GetCount() == 300, "reset rebuilds independent age links");
}

static void TestTallRelitColumn(int n, int y)
{
  using Queue = cutum::UChunkDirtySet;
  Queue dirty;
  for (int i = 0; i < n; ++i)
    dirty.MarkDirty({100 + i, 0, 0});
  const glm::ivec3 relit(2, y, 0);
  dirty.MarkDirtyPriority(relit);
  for (int i = 0; i < 80; ++i)
    dirty.MarkDirtyPriority({-500 - i, 0, 0});
  Queue::Ranking p;
  p.focused = p.relit = true;
  p.column = {2, 0};
  p.relitRadius = 2;
  const auto missing = [](glm::ivec3) { return true; };
  dirty.RankLargeQueue(p, missing);
  Expect(dirty.FirstMeshQueue().front() == relit, "sparse tall relit outside camera probe");
  dirty.MarkDirty(relit, true);
  dirty.MarkDirtyPriority(relit);
  auto copy = dirty;
  dirty.Erase(relit);
  Expect(dirty.CountWithinHorizontalRadius(relit, 0) == 0 &&
         copy.CountWithinHorizontalRadius(relit, 0) == 1, "column unlink isolated");
  copy.RankLargeQueue(p, missing);
  Expect(copy.FirstMeshQueue().front() == relit, "promoted column survives staged copy");
  dirty.Clear();
  for (int i = 0; i < n; ++i)
    dirty.MarkDirty({500 + i, 0, 0});
  for (int i = 0; i < 130; ++i)
    dirty.MarkDirtyPriority({2, y - i, 0});
  for (int i = 0; i < 90; ++i)
    dirty.MarkDirtyPriority({1, i, 0});
  std::vector<glm::ivec3> rejected, retried;
  try
  {
    dirty.RankLargeQueue(p, [&](glm::ivec3 k) {
      rejected.push_back(k);
      if (rejected.size() == 100)
        throw std::bad_alloc{};
      return true;
    });
    Expect(false, "visibility refusal expected");
  }
  catch (const std::bad_alloc &) {}
  dirty.RankLargeQueue(p, [&](glm::ivec3 k) { retried.push_back(k); return true; });
  Expect(retried.size() >= rejected.size() &&
         std::equal(rejected.begin(), rejected.end(), retried.begin()), "same candidates on retry");
  Expect(dirty.FirstMeshQueue().front().x == 2, "first dense boost");
  p.relit = false;
  dirty.MarkDirtyPriority({2, y + 1, 0});
  dirty.MarkDirtyPriority({1, 999, 0});
  bool last = false;
  for (int i = 0; i < 20; ++i)
  {
    size_t probes = 0;
    dirty.RankLargeQueue(p, [&](glm::ivec3) { ++probes; return true; });
    Expect(probes <= Queue::RankingLimit, "dense bounded probes");
    const auto &order = dirty.FirstMeshQueue();
    Expect(order.front() != glm::ivec3(2, y + 1, 0), "no inherited boost");
    last |= std::find(order.begin(), order.begin() + 66, glm::ivec3(2, y - 129, 0))
            != order.begin() + 66 && order.front().x == 2;
    dirty.MarkDirtyPriority({1, 1000 + i, 0});
  }
  Expect(last, "overflow relit considered on fair rotation");
  Expect(dirty.FirstMeshQueue().front().x == 1, "boost consumed once");
}

static void TestBorrowedOrder(int count)
{
  cutum::UChunkDirtySet dirty;
  Expect(dirty.Pending().begin() == dirty.Pending().end(), "empty pending range");
  for (int i = 0; i < count; ++i)
  {
    const glm::ivec3 key(i, 0, 0);
    if (i % 3 == 0) dirty.MarkDirtyPriority(key);
    else dirty.MarkDirty(key);
    if (i % 3 == 1) dirty.PrioritizeScreenRayRemesh(key);
  }
  auto legacy = dirty;
  auto it = dirty.Pending().begin();
  size_t visited = 0;
  for (auto old = legacy.begin(); old != legacy.end(); ++old)
  {
    Expect(it != dirty.Pending().end() && *it == *old &&
           dirty.FindPending(*old) == it, "legacy order and direct lookup");
    ++visited;
    it = dirty.RemoveAt(it);
  }
  Expect(visited == static_cast<size_t>(count) && dirty.empty() &&
         it == dirty.Pending().end(), "remove across lane boundary");
  Expect(dirty.FindPending({1,0,0}) == dirty.Pending().end(), "missing pending");
  dirty.MarkDirty({1,0,0});
  Expect(dirty.IsScreenRayRemesh({1,0,0}), "ray pin transfers on linked retirement");
  Expect(dirty.GetStorageSourceSnapshot().cells[2].capacity == 0,
         "linked consumers need no unified buffer");
}

static void TestSyncTickets(int n)
{
  using Queue = cutum::UChunkDirtySet;
  Queue dirty;
  for (int i = 0; i < n; ++i)
  {
    dirty.MarkDirty({i, 0, 0});
    dirty.MarkDirtyPriority({i, 1, 0});
  }
  auto copy = dirty;
  for (const bool first : {true, false})
  {
    auto ticket = dirty.SyncStart(first, {});
    for (int i = 0; i < n; ++i)
    {
      const auto expected = glm::ivec3(first ? n - 1 - i : i, int(first), 0);
      Expect(ticket.coord == expected && dirty.SyncCurrent(first, ticket), "linked lane order");
      const auto next = dirty.SyncNext(ticket);
      if (first) dirty.MarkDirtyPriority({n + i, 1, 0});
      else dirty.MarkDirty({n + i, 0, 0});
      if (i % 3 == 0)
      {
        dirty.Erase(expected);
        Expect(!dirty.SyncNext(ticket).admission, "retired key has no successor");
        if (first) dirty.MarkDirtyPriority(expected);
        else dirty.MarkDirty(expected);
        Expect(!dirty.SyncCurrent(first, ticket) && copy.SyncCurrent(first, ticket),
               "fresh same-key owner rejects old ticket");
      }
      ticket = dirty.SyncStart(first, next);
    }
    Expect(dirty.LaneViewStale(first), "sync traversal did not refresh the entire lane");
  }
  auto pending = dirty.SyncStart(true, {});
  dirty.MarkDirty(pending.coord, true);
  Expect(!dirty.SyncCurrent(true, pending), "lane change invalidates selection");
  dirty.Clear();
  dirty.MarkDirtyPriority(pending.coord);
  Expect(!dirty.SyncCurrent(true, pending), "world clear cannot revive a ticket");
  Expect(dirty.GetStorageSourceSnapshot().cells[2].capacity == 0, "no unified allocation");
}

int main()
{
  TestSyncTickets(257);
  TestSyncTickets(4096);
  TestBorrowedOrder(257);
  TestBorrowedOrder(4096);
  TestTallRelitColumn(4096, 100000);
  TestTallRelitColumn(257, -99000);
  for (bool first : {true, false})
    for (int n : {257, 4096})
      TestLargeAgePromotion(n, first);
  TestLargeRanking(257);
  TestLargeRanking(4096);
  TestOrderingWindow(257);
  TestOrderingWindow(4096);
  TestRemeshPrefixBoundaries(257);
  TestRemeshPrefixBoundaries(4096);
  TestLinkedLaneRetirement();
  TestDirtyMaintenanceOrder(24);
  TestDirtyMaintenanceOrder(64);
  cutum::UChunkDirtySet dirty;

  dirty.MarkDirty(glm::ivec3{0, 0, 0});
  Expect(dirty.GetCount() == 1, "first MarkDirty should add one entry");

  dirty.MarkDirty(glm::ivec3{0, 0, 0});
  Expect(dirty.GetCount() == 1, "duplicate MarkDirty should dedup");

  dirty.MarkDirty(glm::ivec3{1, 0, 0});
  Expect(dirty.GetCount() == 2, "second chunk should increase dirty count");

  dirty.Erase(glm::ivec3{0, 0, 0});
  Expect(dirty.GetCount() == 1,
         "Erase should remove coord from dirty queue (RemoveChunk uses this)");

  // Missing-mesh class wins over nearer remesh (focus-band holes first).
  dirty.Clear();
  dirty.MarkDirty(glm::ivec3{3, 0, 0}); // far missing
  dirty.MarkDirty(glm::ivec3{0, 2, 0}); // near remesh
  dirty.MarkDirty(glm::ivec3{0, 0, 0}); // near missing
  dirty.MarkDirty(glm::ivec3{1, 0, 0}); // dist 1 missing
  auto missing = [](glm::ivec3 c)
  { return c.y == 0; };
  dirty.SortByDistanceKey(glm::ivec3{0, 0, 0}, /*preferred_cy=*/0,
                          /*prefer_lower_cy=*/false, /*vertical_valid=*/true,
                          missing);
  Expect(dirty.begin()->x == 0 && dirty.begin()->y == 0,
         "missing-first: underfeet missing before other missing");
  Expect((dirty.begin() + 1)->x == 1 && (dirty.begin() + 1)->y == 0,
         "missing-first: dist-1 missing before far missing");
  Expect((dirty.begin() + 2)->x == 3 && (dirty.begin() + 2)->y == 0,
         "missing-first: far missing before near remesh");
  Expect((dirty.begin() + 3)->x == 0 && (dirty.begin() + 3)->y == 2,
         "missing-first: near remesh last among this set");

  // Forward bias: ahead missing drains before side missing at same Chebyshev.
  dirty.Clear();
  dirty.MarkDirty(glm::ivec3{-2, 0, 0}); // ahead (west) when facing -X
  dirty.MarkDirty(glm::ivec3{0, 0, 2});  // side
  dirty.SortByDistanceKey(glm::ivec3{0, 0, 0}, 0, false, true, missing,
                          /*forward_bias_k=*/1.0f, glm::vec2(-1.0f, 0.0f));
  Expect(dirty.begin()->x == -2,
         "forward bias: ahead chunk before side at equal Chebyshev");

  // Vertical priority within same class + same effective dist.
  dirty.Clear();
  dirty.MarkDirty(glm::ivec3{0, 0, 0});
  dirty.MarkDirty(glm::ivec3{0, 3, 0});
  dirty.MarkDirty(glm::ivec3{0, 1, 0});
  dirty.SortByDistanceKey(glm::ivec3{0, 0, 0}, /*preferred_cy=*/3,
                          /*prefer_lower_cy=*/false, /*vertical_valid=*/true,
                          {});
  Expect(dirty.begin()->y == 3, "above water: preferred cy should drain first");

  dirty.Clear();
  dirty.MarkDirty(glm::ivec3{0, 3, 0});
  dirty.MarkDirty(glm::ivec3{0, 0, 0});
  dirty.MarkDirty(glm::ivec3{0, 1, 0});
  dirty.SortByDistanceKey(glm::ivec3{0, 0, 0}, /*preferred_cy=*/3,
                          /*prefer_lower_cy=*/true, /*vertical_valid=*/true,
                          {});
  Expect(dirty.begin()->y == 0, "underwater: lower cy should drain first");

  // Partial sort: front window matches full sort order; tail may be unsorted.
  dirty.Clear();
  for (int x = 5; x >= 0; --x)
  {
    dirty.MarkDirty(glm::ivec3{x, 0, 0});
  }
  dirty.PartialSortByDistanceKey(glm::ivec3{0, 0, 0}, 0, false, true, missing,
                                 /*keep_front=*/3);
  Expect(dirty.begin()->x == 0, "partial_sort: nearest missing first");
  Expect((dirty.begin() + 1)->x == 1, "partial_sort: second nearest");
  Expect((dirty.begin() + 2)->x == 2, "partial_sort: third nearest");

  dirty.Clear();
  const glm::ivec3 ray(-5, -3, 3);
  Expect(!dirty.PrioritizeScreenRayFirstMesh(ray) &&
             !dirty.IsScreenRayFirstMesh(ray),
         "ray urgency cannot create a detached FirstMesh owner");
  dirty.MarkDirtyPriority(ray);
  dirty.AdvanceScheduleFrame();
  const auto ray_age = dirty.GetEnqueueAgeFrames(ray);
  Expect(dirty.PrioritizeScreenRayFirstMesh(ray) &&
             dirty.PrioritizeScreenRayFirstMesh(ray) && dirty.GetCount() == 1 &&
             dirty.GetEnqueueAgeFrames(ray) == ray_age,
         "repeated ray witnesses preserve one dirty owner and its age");
  dirty.MarkDirtyPriority(ray);
  dirty.SortByDistanceKey({-3, -3, 3}, -3, false, true, {});
  dirty.PrioritizeAgedNearHorizontal({-3, -3, 3}, 4, 0);
  Expect(dirty.IsScreenRayFirstMesh(ray),
         "queue sorting and re-admission retain exact slice urgency");
  dirty.RemoveAt(dirty.begin());
  Expect(!dirty.IsScreenRayFirstMesh(ray) && dirty.empty(),
         "consuming a FirstMesh queue entry retires its urgency hint");
  dirty.MarkDirtyPriority(ray);
  Expect(!dirty.IsScreenRayFirstMesh(ray),
         "a later FirstMesh incarnation cannot inherit a consumed hint");
  dirty.PrioritizeScreenRayFirstMesh(ray);
  dirty.Erase(ray);
  Expect(!dirty.IsScreenRayFirstMesh(ray),
         "eviction retires queued ray urgency");
  dirty.MarkDirtyPriority(ray);
  dirty.PrioritizeScreenRayFirstMesh(ray);
  dirty.Clear();
  Expect(!dirty.IsScreenRayFirstMesh(ray),
         "world cancellation retires ray urgency");
  dirty.MarkDirty(ray);
  Expect(!dirty.PrioritizeScreenRayFirstMesh(ray),
         "FirstMesh urgency cannot reclassify existing remesh work");

  {
    using namespace cutum;
    const glm::ivec3 focus(INT_MIN,INT_MIN,INT_MAX);
    const glm::ivec3 far(INT_MAX,INT_MAX,INT_MIN), nearKey(INT_MIN+2,INT_MIN+2,INT_MAX);
    UChunkDirtySet motion;
    motion.MarkDirtyPriority(nearKey);
    motion.MarkDirtyPriority(far);
    motion.MarkDirtyPriority(focus);
    motion.MarkDirtyPriority({INT_MIN,INT_MAX,INT_MAX});
    Expect(motion.CountWithinHorizontalRadius(focus,-1)==0 &&
           motion.CountWithinHorizontalRadius(focus,0)==2 &&
           motion.CountWithinHorizontalRadius(focus,1)==2 &&
           motion.CountWithinHorizontalRadius(focus,INT_MAX)==3 &&
           motion.CountWithinHorizontalRadius(far,INT_MAX)==1,"signed sparse column counts");
    motion.SortByDistanceKey(focus,INT_MIN,false,true,{},1.0f,{1,0});
    Expect(motion.FirstMeshQueue().front()==focus && motion.FirstMeshQueue().back()==far,
           "full range horizontal and preferred vertical order");
    motion.BoostForwardApproachFirstMesh(focus,{1,0},0,3,3,0,INT_MIN,false,true,1.0f);
    Expect(motion.FirstMeshQueue()[0]==focus && motion.FirstMeshQueue()[1]==nearKey,
           "forward approach excludes distant vertical work");
    motion.PartialSortByDistanceKey(far,INT_MAX,false,true,{},1);
    Expect(motion.FirstMeshQueue().front()==far,"focus reversal");
    motion.Clear();
    motion.MarkDirty(far);
    motion.MarkDirty(nearKey);
    motion.MarkDirty(focus);
    Expect(motion.MaybeDropFarthest(focus,2,0,{})==1 && !motion.Contains(far) &&
           motion.Contains(nearKey),"farthest remesh survives no wraparound");
    for(int x=-5;x<=5;++x)
      for(int z=-5;z<=5;++z) motion.MarkDirty({x,0,z});
    Expect(motion.CountWithinHorizontalRadius({},3)==49,"dense window direct probes");
    DirtyMotionDomain::Inputs bad{};
    bad.back()=SIZE_MAX;
    Expect(!DirtyMotionDomain::Read(motion,bad),"unsupported cancellation union");
  }
  std::cout << "world_mesh_service_test: OK" << std::endl;
  return 0;
}
