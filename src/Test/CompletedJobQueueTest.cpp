#include "Core/Jobs/JobThreadPool.h"
#include "Test/OrdinaryNewObservation.h"

#include <iostream>
#include <memory>
#include <string>

namespace
{

constexpr const char *kTestName = "completed_job_queue_test";

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << kTestName << " FAIL: " << msg << "\n";
    std::exit(1);
  }
}

bool CheckWrappedResize(std::size_t cap, std::size_t refusal)
{
  cutum::UCompletedJobQueue<std::unique_ptr<int>> queue;
  queue.SetCapacity(5);
  for (int value = 1; value <= 5; ++value)
    queue.Push(std::make_unique<int>(value));
  (void)queue.DrainUpTo(2);
  queue.Push(std::make_unique<int>(6));
  queue.Push(std::make_unique<int>(7));
  const auto original = queue.GetStorageSnapshot();
  bool refused = false;
  observation::Counts failed;
  {
    observation::Scope measure(refusal);
    try { (void)queue.SetCapacity(cap); }
    catch (const std::bad_alloc &) { refused = true; }
    failed = observation::Snapshot();
  }
  size_t visited = 0;
  bool ordered = true;
  queue.InspectValues([&](const auto &value) {
    ordered &= value && *value == static_cast<int>(3 + visited);
    ++visited;
  });
  const auto after_failure = queue.GetStorageSnapshot();
  const bool preserved = refused && queue.Capacity() == 5 && after_failure.count == original.count &&
      after_failure.slots == original.slots && ordered && visited == 5 && !queue.DiscardedOverflow();
  std::cout << "queue_resize_refusal cap=" << cap << " prefix=" << refusal
            << " preserved=" << preserved << " live=" << failed.live << '\n';
  if (!preserved || failed.live)
    return false;

  std::vector<std::unique_ptr<int>> evicted;
  observation::Counts success;
  {
    observation::Scope measure;
    evicted = queue.SetCapacity(cap);
    success = observation::Snapshot();
  }
  const size_t drop = cap == 2 ? 3 : 0;
  const auto backing = queue.GetStorageSnapshot();
  bool valid = backing.count == 5 - drop && backing.slots == (cap ? cap : 5) && queue.Capacity() == cap &&
      evicted.size() == drop && queue.DiscardedOverflow() == drop;
  for (size_t i = 0; i < evicted.size(); ++i)
    valid &= evicted[i] && *evicted[i] == static_cast<int>(3 + i);
  const auto kept = queue.DrainAll();
  valid &= kept.size() == 5 - drop;
  for (size_t i = 0; i < kept.size(); ++i)
    valid &= kept[i] && *kept[i] == static_cast<int>(3 + drop + i);
  std::cout << "queue_resize_success cap=" << cap << " slots=" << backing.slots
            << " evicted=" << drop << " attempts=" << success.attempts
            << " observed_peak=" << success.peak << '\n';
  return valid && success.attempts == (drop ? 2 : 1);
}

void CheckLosslessWrappedGrowth()
{
  struct AllocatingMove
  {
    AllocatingMove() = default;
    explicit AllocatingMove(int n) : value(std::make_unique<int>(n)) {}
    AllocatingMove(AllocatingMove &&other) : value(std::move(other.value)) {}
    AllocatingMove &operator=(AllocatingMove &&) noexcept = default;
    std::unique_ptr<int> value;
    std::unique_ptr<int> shell{std::make_unique<int>(0)};
  };

  cutum::UCompletedJobQueue<AllocatingMove> queue;
  queue.ReserveStorage(4);
  const auto no_eviction = [](const AllocatingMove &) { Expect(false, "lossless ring cannot evict"); };
  for (int n = 0; n < 3; ++n)
    queue.PushRetiringOldest(AllocatingMove(n), no_eviction);
  (void)queue.DrainUpTo(2);
  for (int n = 3; n < 5; ++n)
    queue.PushRetiringOldest(AllocatingMove(n), no_eviction);

  AllocatingMove incoming(5);
  std::size_t failures = 0;
  for (; failures < 16; ++failures)
  {
    bool refused = false;
    observation::Counts counts;
    {
      observation::Scope observe(failures);
      try { queue.PushRetiringOldest(std::move(incoming), no_eviction); }
      catch (const std::bad_alloc &) { refused = true; }
      counts = observation::Snapshot();
    }
    if (!refused)
      break;
    int expected = 2;
    queue.InspectValues([&](const auto &entry) {
      Expect(entry.value && *entry.value == expected++, "refused wrapped growth retains value ownership and order");
    });
    Expect(expected == 5 && incoming.value && *incoming.value == 5 && !counts.live,
           "refused wrapped growth leaves incoming and ready values intact");
  }
  const auto ready = queue.DrainUpTo(4);
  Expect(failures > 0 && failures < 16 && ready.size() == 4 && !queue.DiscardedOverflow(),
         "wrapped growth succeeds after all refused allocations");
  for (std::size_t i = 0; i < ready.size(); ++i)
    Expect(ready[i].value && *ready[i].value == static_cast<int>(i) + 2,
           "wrapped growth publishes the exact FIFO");
  std::cout << "queue_lossless_wrapped_growth refusals=" << failures << " exact=1 PASS\n";
}

} // namespace

int main()
{
  const bool shrink_first = CheckWrappedResize(2, 0);
  const bool shrink_second = CheckWrappedResize(2, 1);
  const bool grow = CheckWrappedResize(8, 0);
  const bool uncapped = CheckWrappedResize(0, 0);
  Expect(shrink_first && shrink_second && grow && uncapped,
         "wrapped resize preserves owners at each allocation refusal and transfers exact FIFO on retry");
  CheckLosslessWrappedGrowth();
  cutum::UCompletedJobQueue<int> reserved;
  reserved.ReserveStorage(8);
  const auto storage=reserved.GetStorageSnapshot();
  Expect(storage.count==0 && storage.slots>=8 && storage.bytes==storage.slots*sizeof(int),
         "reserved storage accounts capacity without creating items");
  for(int cycle=0;cycle<1000;++cycle) {
    for(int n=0;n<8;++n) reserved.Push(n);
    const auto full=reserved.GetStorageSnapshot();
    Expect(full.count==8 && full.bytes==storage.bytes,"repeated full cohorts reuse reserved storage");
    const auto batch=reserved.DrainAll();
    Expect(batch.size()==8 && batch.front()==0 && batch.back()==7,"reserved cohorts stay lossless");
    Expect(reserved.GetStorageSnapshot().bytes==storage.bytes && reserved.DiscardedOverflow()==0,
           "drain retains fixed empty slots without overflow");
  }
  for (int n = 0; n < 3; ++n)
    reserved.Push(n);
  Expect(reserved.DrainUpTo(2) == std::vector<int>({0, 1}), "advance the reserved ring head");
  for (int n = 3; n < 6; ++n)
    reserved.Push(n);
  Expect(reserved.GetStorageSnapshot().bytes == storage.bytes &&
             reserved.DrainAll() == std::vector<int>({2, 3, 4, 5}) &&
             reserved.DiscardedOverflow() == 0,
         "growth through a wrapped ring uses the reserve and preserves order");
  for (int n = 0; n < 8; ++n)
    reserved.Push(n);
  (void)reserved.DrainUpTo(3);
  reserved.Push(8);
  {
    observation::Scope no_allocations(0);
    Expect(reserved.EraseIf([](int n) { return n % 2 != 0; }) == 3 &&
               observation::Snapshot().attempts == 0,
           "retire cancelled entries from a wrapped ring without allocating");
  }
  Expect(reserved.GetStorageSnapshot().bytes == storage.bytes &&
             reserved.DrainAll() == std::vector<int>({4, 6, 8}),
         "cancellation preserves reserved backing and FIFO");
  cutum::UCompletedJobQueue<int> q;
  q.SetCapacity(3);
  Expect(q.Capacity() == 3, "capacity set");
  Expect(q.Size() == 0, "empty start");

  Expect(!q.PushDropOldest(1), "push 1 no drop");
  Expect(!q.PushDropOldest(2), "push 2 no drop");
  Expect(!q.PushDropOldest(3), "push 3 no drop");
  Expect(q.Size() == 3, "full size");

  int dropped = -1;
  Expect(q.PushDropOldest(4, &dropped), "push 4 drops oldest");
  Expect(dropped == 1, "dropped was 1");
  Expect(q.Size() == 3, "size stays at cap");
  Expect(q.DiscardedOverflow() == 1, "discarded++");

  Expect(q.PushDropOldest(5, &dropped), "push 5 drops");
  Expect(dropped == 2, "dropped was 2");
  Expect(q.DiscardedOverflow() == 2, "discarded==2");

  auto drained = q.DrainAll();
  Expect(drained.size() == 3, "drain 3");
  Expect(drained[0] == 3 && drained[1] == 4 && drained[2] == 5,
         "kept newest 3,4,5");
  Expect(q.Size() == 0, "empty after drain");
  Expect(q.Empty(), "Empty()");

  Expect(!q.Any([](int) { return true; }), "Any empty false");
  Expect(!q.PushDropOldest(10), "push for Any");
  Expect(!q.PushDropOldest(20), "push for Any 2");
  Expect(q.Any([](int v) { return v == 20; }), "Any finds 20");
  Expect(!q.Any([](int v) { return v == 99; }), "Any misses 99");
  (void)q.DrainAll();

  // Population invalidations must survive the per-frame drain limit. New
  // arrivals while a suffix is pending must also preserve FIFO across wrap.
  cutum::UCompletedJobQueue<int> population;
  for (int i = 0; i < 1800; ++i)
    population.Push(i);
  auto first_frame = population.DrainUpTo(512);
  Expect(first_frame.size() == 512 && population.Size() == 1288,
         "bounded drain retains events beyond the frame budget");
  for (int i = 1800; i < 2500; ++i)
    population.Push(i);
  int expected = 0;
  for (int value : first_frame)
    Expect(value == expected++, "initial population batch ordered");
  while (!population.Empty())
  {
    const auto frame = population.DrainUpTo(512);
    Expect(frame.size() <= 512, "population drain work remains bounded");
    for (int value : frame)
      Expect(value == expected++, "no lost or duplicated population event");
  }
  Expect(expected == 2500 && population.DiscardedOverflow() == 0,
         "all population events eventually delivered");

  std::cout << kTestName << " OK\n";
  return 0;
}
