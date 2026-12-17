#include "Render/Mesh/MeshReconcileSnapshot.h"
#include "World/Chunks/ChunkManager.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
#include <iostream>
#include <unordered_map>

static void Expect(bool value, const char *message)
{
  if (!value)
  {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

namespace cutum
{
struct MeshReconcileResidentOrderTestAccess
{
  static glm::ivec3 Next(const MeshReconcileResidentOrder &order)
  { return order.Next_; }
  static void ExhaustNextPass(MeshReconcileResidentOrder &order)
  { order.Epoch_ = std::numeric_limits<uint64_t>::max(); order.Remaining_ = 0; }
};
}

struct ResidentNode
{
  cutum::MeshReconcileNodeLinks ReconcileLinks;
  uint64_t visits{0};
};
struct CountingResidents : std::unordered_map<glm::ivec3, ResidentNode, cutum::IVec3Hash>
{
  using Base = std::unordered_map<glm::ivec3, ResidentNode, cutum::IVec3Hash>;
  mutable size_t begins{0}, iterator_steps{0}, dereferences{0}, finds{0};
  struct ConstIterator
  {
    Base::const_iterator inner;
    const CountingResidents *owner;
    const Base::value_type &operator*() const
    { ++owner->dereferences; return *inner; }
    ConstIterator &operator++()
    { ++owner->iterator_steps; ++inner; return *this; }
    bool operator!=(const ConstIterator &other) const { return inner != other.inner; }
  };
  struct Iterator
  {
    Base::iterator inner;
    CountingResidents *owner;
    Base::value_type &operator*() const
    { ++owner->dereferences; return *inner; }
    Iterator &operator++()
    { ++owner->iterator_steps; ++inner; return *this; }
    bool operator!=(Base::iterator other) const { return inner != other; }
  };
  Iterator begin() { ++begins; return {Base::begin(), this}; }
  Base::iterator end() { return Base::end(); }
  ConstIterator begin() const { ++begins; return {Base::begin(), this}; }
  ConstIterator end() const { return {Base::end(), this}; }
  Base::iterator find(glm::ivec3 coord) { ++finds; return Base::find(coord); }
  void ResetCounters() const { begins = iterator_steps = dereferences = finds = 0; }
};
static void Admit(CountingResidents &map, cutum::MeshReconcileResidentOrder &order,
                  glm::ivec3 coord)
{
  const auto admitted = map.try_emplace(coord);
  if (admitted.second)
    Expect(order.LinkAfterSuccessfulAdmission(map, coord), "actual admitted node links");
}
static void Retire(CountingResidents &map, cutum::MeshReconcileResidentOrder &order,
                   glm::ivec3 coord)
{
  const auto found = map.find(coord);
  if (found == map.end()) return;
  Expect(order.UnlinkBeforeErase(map, coord), "actual retired node unlinks");
  map.erase(found);
}
static cutum::MeshReconcileResidentOrder::VisitStats
Visit(CountingResidents &map, cutum::MeshReconcileResidentOrder &order,
      size_t budget, std::vector<glm::ivec3> &visited)
{
  map.ResetCounters();
  const auto stats = order.Visit(map, budget, [&](glm::ivec3 coord, ResidentNode &node)
  { ++node.visits; visited.push_back(coord); });
  Expect(!stats.invalid_cursor && stats.examined == stats.visited &&
             stats.examined <= budget && map.finds <= budget,
         "all maintenance record/lookups stay within the fixed budget");
  Expect(map.begins == 0 && map.iterator_steps == 0 && map.dereferences == 0,
         "maintenance never traverses the resident map or copies a full snapshot");
  return stats;
}
static void TestResidentOrder()
{
  using cutum::MeshReconcileResidentOrder;
  using Access = cutum::MeshReconcileResidentOrderTestAccess;
  static constexpr size_t budget = 16, target_count = 257, churn_passes = 256;
  {
    CountingResidents map;
    MeshReconcileResidentOrder order;
    for (int i = 0; i < 17; ++i) Admit(map, order, {i, 0, 0});
    std::vector<glm::ivec3> visited;
    const auto initial_next = Access::Next(order);
    Expect(Visit(map, order, 0, visited).visited == 0 &&
               Access::Next(order) == initial_next,
           "zero budget neither scans nor advances a pass");
    const auto first = Visit(map, order, budget, visited);
    Expect(first.visited == 16 && !first.pass_complete, "17-record pass retains its old tail");
    Admit(map, order, {100, 0, 0});
    Admit(map, order, {101, 0, 0});
    const auto tail = Visit(map, order, budget, visited);
    Expect(tail.visited == 1 && tail.pass_complete && visited.size() == 17 &&
               visited.back() == glm::ivec3(16, 0, 0),
           "old tail alone completes this call; arrivals cannot enter its spare budget");
    visited.clear();
    const auto next_first = Visit(map, order, budget, visited);
    const auto next_last = Visit(map, order, budget, visited);
    Expect(!next_first.pass_complete && next_last.pass_complete,
           "the retained19-node next pass completes in exactly two bounded calls");
    Expect(visited.size() == 19 && std::find(visited.begin(), visited.end(), glm::ivec3(100,0,0)) != visited.end() &&
               std::find(visited.begin(), visited.end(), glm::ivec3(101,0,0)) != visited.end(),
           "every retained arrival joins the immediately following complete pass");
    std::printf("mesh_reconcile_boundary first=%zu old_tail=%zu next_pass=%zu next_calls=2 full_copies=0\n",
                first.visited, tail.visited, next_first.visited + next_last.visited);
  }
  {
    CountingResidents map;
    MeshReconcileResidentOrder order;
    for (int i = 0; i < static_cast<int>(target_count); ++i) Admit(map, order, {i,0,0});
    std::vector<glm::ivec3> visited;
    size_t calls = 0, max_work = 0, total = 0;
    for (; calls < 17; ++calls)
    {
      const auto stats = Visit(map, order, budget, visited);
      max_work = std::max(max_work, stats.examined);
      total += stats.visited;
      Expect(stats.pass_complete == (calls == 16), "static pass has exactly 17 bounded calls");
    }
    Expect(total == target_count && visited.size() == target_count,
           "257 records produce exactly257 source visits and zero boundary copies");
    std::printf("mesh_reconcile_static records=%zu calls=%zu visits=%zu max_work=%zu full_copies=0\n",
                target_count, calls, total, max_work);
  }
  {
    CountingResidents map;
    MeshReconcileResidentOrder order;
    bool persistent[target_count];
    std::fill(std::begin(persistent), std::end(persistent), true);
    for (int i = 0; i < static_cast<int>(target_count); ++i) Admit(map, order, {i,0,0});
    size_t previous_buckets = map.bucket_count(), rehashes = 0;
    size_t deadline = 17, elapsed = 0, arrivals = 0, erases = 0;
    size_t deadline_checks = 0, failures = 0, max_work = 0, passes = 0;
    uint64_t required_visits[target_count]{};
    std::fill(std::begin(required_visits), std::end(required_visits), 1);
    std::vector<glm::ivec3> visited;
    for (size_t call = 0; call < churn_passes; ++call)
    {
      visited.clear();
      const auto stats = Visit(map, order, budget, visited);
      max_work = std::max(max_work, stats.examined);
      passes += stats.pass_complete;
      if (++elapsed >= deadline)
        for (int i = 0; i < static_cast<int>(target_count); ++i)
          if (persistent[i])
          {
            ++deadline_checks;
            const bool fair = map.find({i,0,0})->second.visits >= required_visits[i];
            failures += !fair;
            Expect(fair, "surviving target meets its declared pass-aware fairness deadline");
          }
      const auto anchor = Access::Next(order);
      if (anchor.z == 0 && anchor.x >= 0 && anchor.x < static_cast<int>(target_count))
        persistent[anchor.x] = false;
      Retire(map, order, anchor);
      ++erases;
      Admit(map, order, anchor);
      for (int added = 0; added < 2; ++added)
        Admit(map, order, {100000 + static_cast<int>(arrivals++),0,1});
      if (map.bucket_count() != previous_buckets)
      {
        ++rehashes;
        previous_buckets = map.bucket_count();
        // A new witness can be in the visited prefix of the active pass.
        // Bound its next service by this remaining old pass plus one complete
        // following pass, accounting for <=2 arrivals/call in both intervals.
        // Fixed D=2*ceil((N+2*ceil(N/16))/16)+2 is predeclared before execution.
        const size_t first_bound = (map.size() + budget - 1) / budget;
        deadline = 2 * ((map.size() + 2 * first_bound + budget - 1) / budget) + 2;
        elapsed = 0;
        for (int i = 0; i < static_cast<int>(target_count); ++i)
          if (persistent[i]) required_visits[i] = map.find({i,0,0})->second.visits + 1;
      }
    }
    size_t survivors = 0;
    for (bool alive : persistent) survivors += alive;
    Expect(rehashes > 0 && survivors > 0 && deadline_checks > 0 && elapsed >= deadline,
           "natural rehash and persistent fairness checks are nonvacuous");
    std::printf("mesh_reconcile_churn calls=%zu arrivals=%zu anchor_erases=%zu natural_rehashes=%zu "
                "survivors=%zu deadline_checks=%zu failures=%zu max_work=%zu completed_passes=%zu full_copies=0\n",
                churn_passes, arrivals, erases, rehashes, survivors, deadline_checks, failures, max_work, passes);
    auto copied = map;
    auto copied_order = order;
    std::vector<glm::ivec3> copy_visits;
    Visit(copied, copied_order, budget, copy_visits);
    Expect(copied.find(copy_visits.front())->second.visits == map.find(copy_visits.front())->second.visits + 1,
           "copy owns independent resident nodes and phase metadata");
    // Simulate actual clear/world retirement: no old cursor may dereference.
    map.clear(); order.Clear(); visited.clear();
    Expect(Visit(map, order, budget, visited).visited == 0, "clear retires all pass state");
    Admit(map, order, {7,7,7});
    Expect(Visit(map, order, budget, visited).visited == 1, "new world starts a fresh pass");
    Retire(map, order, {7,7,7});
    Admit(map, order, {8,8,8});
    Expect(Visit(map, order, budget, visited).visited == 1, "last-node erase/reinsert resets ownership");
    // Checked exhaustion cannot wrap tags or trigger an O(N) rebase.
    Access::ExhaustNextPass(order);
    bool refused = false;
    try { order.Visit(map, budget, [](glm::ivec3, ResidentNode &) {}); }
    catch (const std::overflow_error &) { refused = true; }
    Expect(refused, "epoch exhaustion is explicit and preserves retained nodes");
    Expect(map.size() == 1, "epoch refusal does not erase residents");
    // Defensive corruption control: missing key is rejected, never dereferenced.
    map.clear(); order.Clear(); Admit(map, order, {9,9,9}); Admit(map, order, {10,10,10});
    map.erase(Access::Next(order));
    const auto missing = order.Visit(map, budget, [](glm::ivec3, ResidentNode &) {});
    Expect(missing.invalid_cursor && missing.visited == 0, "missing cursor fails closed without scanning");
  }
  {
    CountingResidents map;
    MeshReconcileResidentOrder order;
    for (int i = 0; i < 17; ++i) Admit(map, order, {i,0,0});
    int attempts[17]{};
    const auto visitor = [&](glm::ivec3 coord, ResidentNode &node)
    {
      ++attempts[coord.x];
      if (coord.x == 0 && attempts[0] == 1)
        throw std::bad_alloc();
      ++node.visits;
    };
    bool refused = false;
    size_t max_lookups = 0;
    map.ResetCounters();
    try { order.Visit(map, budget, visitor); }
    catch (const std::bad_alloc &) { refused = true; }
    max_lookups = std::max(max_lookups, map.finds);
    Expect(refused && map.size() == 17 && map.finds == 1 &&
               map.begins == 0 && map.iterator_steps == 0 &&
               Access::Next(order) == glm::ivec3(1,0,0) &&
               map.at({0,0,0}).visits == 0,
           "bad_alloc preserves live records and advances without fake success or scan");
    map.ResetCounters();
    const auto tail = order.Visit(map, budget, visitor);
    max_lookups = std::max(max_lookups, map.finds);
    Expect(!tail.invalid_cursor && tail.visited == 16 && tail.examined == 16 &&
               tail.pass_complete && attempts[0] == 1 && map.finds <= budget &&
               map.begins == 0 && map.iterator_steps == 0,
           "visitor refusal never restarts or starves the old pass tail");
    for (int i = 1; i < 17; ++i)
      Expect(map.at({i,0,0}).visits == 1,
             "every retained old-tail record is serviced after allocation refusal");
    map.ResetCounters();
    const auto retry = order.Visit(map, budget, visitor);
    max_lookups = std::max(max_lookups, map.finds);
    Expect(!retry.invalid_cursor && retry.examined <= budget &&
               attempts[0] == 2 && map.at({0,0,0}).visits == 1 &&
               map.finds <= budget && map.begins == 0 && map.iterator_steps == 0,
           "failed coordinate is attempted on the next pass with no false cooldown");
    std::printf("mesh_reconcile_visitor_refusal caught=%d residents=%zu "
                "old_tail_visits=%zu failed_attempts=%d failed_successes=%llu "
                "retry_visits=%zu max_lookups=%zu map_steps=%zu\n",
                refused ? 1 : 0, map.size(), tail.visited, attempts[0],
                static_cast<unsigned long long>(map.at({0,0,0}).visits),
                retry.visited, max_lookups, map.iterator_steps);
  }
  std::printf("mesh_reconcile_layout links=%zu order=%zu old_vector_plus_cursor=%zu extra_heap_owners=0\n",
              sizeof(cutum::MeshReconcileNodeLinks), sizeof(MeshReconcileResidentOrder),
              sizeof(std::vector<glm::ivec3>) + sizeof(size_t));
}
static int OriginalBoundaryCopyControl()
{
  CountingResidents map;
  for (int i = 0; i < 257; ++i) map.try_emplace(glm::ivec3(i,0,0));
  map.ResetCounters();
  std::vector<glm::ivec3> keys;
  size_t cursor = 0;
  cutum::RefreshMeshReconcileSnapshot(map, keys, cursor);
  std::printf("mesh_reconcile_original_boundary records=%zu copied=%zu iterator_steps=%zu budget=16\n",
              map.size(), keys.size(), map.iterator_steps);
  if (keys.size() > 16 || map.iterator_steps > 16)
  {
    std::cerr << "FAIL: genuine original pass-boundary copy exceeds fixed16 work budget\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
  if (argc == 2 && std::strcmp(argv[1], "--original-boundary-copy") == 0)
    return OriginalBoundaryCopyControl();
  if (argc != 1) return EXIT_FAILURE;
  TestResidentOrder();
  std::unordered_map<glm::ivec3, int, cutum::IVec3Hash> meshes;
  const glm::ivec3 old(0, -3, 0), kept(1, -3, 0), arrived(2, -3, 0);
  meshes[old] = 1;
  meshes[kept] = 1;
  std::vector<glm::ivec3> keys;
  size_t cursor = 0;
  Expect(cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor),
         "initial snapshot captured");
  cursor = 1;
  meshes.erase(old);
  meshes[arrived] = 1;
  Expect(!cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor),
         "a partial pass must not restart and starve its tail");
  cursor = keys.size();
  Expect(cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor),
         "completed pass refreshes membership even at unchanged cache size");
  Expect(cursor == 0 &&
             std::find(keys.begin(), keys.end(), arrived) != keys.end() &&
             std::find(keys.begin(), keys.end(), old) == keys.end(),
         "newly streamed meshes are serviced on the next pass");
  meshes.clear();
  Expect(cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor) &&
             keys.empty(),
         "clear retires stale keys");
  meshes[arrived] = 2;
  Expect(cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor) &&
             keys.size() == 1,
         "new world membership is captured after clear");
  // Even a growing/shrinking live cache must not restart the bounded pass.
  // Its stable tail must be serviced before newly arrived keys join a pass.
  meshes.clear();
  meshes[old] = 1;
  meshes[kept] = 1;
  keys.clear();
  cursor = 0;
  cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor);
  const auto stable_keys = keys;
  cursor = 1;
  for (int tick = 0; tick < 20; ++tick)
  {
    meshes[{10 + tick, -3, 0}] = 1;
    Expect(!cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor) &&
               keys == stable_keys && cursor == 1,
           "cache growth must not restart a partially consumed pass");
  }
  meshes.erase(old);
  Expect(!cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor) &&
             keys == stable_keys && cursor == 1,
         "cache shrink must not discard the unvisited snapshot tail");
  cursor = keys.size();
  Expect(cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor) &&
             keys.size() == meshes.size() && cursor == 0 &&
             std::find(keys.begin(), keys.end(), old) == keys.end(),
         "the next pass incorporates every retained arrival and omits retired keys");
  meshes.clear();
  for (int i = 0; i < 32; ++i)
    meshes[{i, -3, 0}] = 1;
  keys.clear();
  cursor = 0;
  cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor);
  const auto initial_pass = keys;
  std::vector<glm::ivec3> visited;
  for (int frame = 0; frame < 32; ++frame)
  {
    meshes[{100 + frame, -3, 0}] = 1;
    cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor);
    // Match the production reconciliation consumer's one-check frame budget.
    visited.push_back(keys[cursor++]);
  }
  Expect(visited == initial_pass,
         "continuous arrivals must not starve any key in a bounded pass");
  cutum::RefreshMeshReconcileSnapshot(meshes, keys, cursor);
  Expect(keys.size() == 64 && cursor == 0,
         "every queued arrival joins the immediately following pass");
  return EXIT_SUCCESS;
}
