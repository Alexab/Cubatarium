#include "Test/TestSupport.h"
#include "Activity/CreatureTickBudget.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <vector>

static constexpr cutum::test::FatalExpectations Expect{"creature_tick_budget_test"};

int main()
{
  using cutum::UCreatureTickBudget;

  Expect(UCreatureTickBudget::BudgetFor(10) == 10, "small worlds tick everyone");
  Expect(UCreatureTickBudget::BudgetFor(200) == 50, "a quarter of a crowd");

  // 200 creatures of mixed behaviours: under stress every creature is ticked
  // within 4 ticks, none twice before the others, and each gets the time it
  // missed.
  std::vector<uint64_t> ids;
  for (uint64_t id = 1; id <= 200; ++id)
  {
    ids.push_back(id);
  }
  UCreatureTickBudget budget;
  std::map<uint64_t, int> ticks;
  std::map<uint64_t, float> lastDt;
  for (int tick = 0; tick < 4; ++tick)
  {
    for (const auto &[id, dt] : budget.Select(ids, 0.05f,
                                              UCreatureTickBudget::BudgetFor(ids.size())))
    {
      ++ticks[id];
      lastDt[id] = dt;
    }
  }
  Expect(ticks.size() == 200, "everyone ticked within 4 stress ticks");
  for (const auto &[id, count] : ticks)
  {
    Expect(count == 1, "nobody ticked twice before the others");
  }
  Expect(std::abs(lastDt[1] - 0.05f) < 1e-5f, "first slice owed one tick");
  Expect(std::abs(lastDt[200] - 0.20f) < 1e-5f,
         "last slice gets the four ticks it waited for");

  // The cursor survives creatures joining and leaving.
  ids.erase(ids.begin(), ids.begin() + 10);
  ids.push_back(500);
  const auto next = budget.Select(ids, 0.05f, 5);
  Expect(next[0].first == 500 && next[1].first == 11,
         "a newcomer after the cursor goes next, then it wraps to the lowest live id");
  budget.Remove(12);

  // Long waits are capped.
  UCreatureTickBudget slow;
  const std::vector<uint64_t> crowd(ids.begin(), ids.end());
  for (int i = 0; i < 30; ++i)
  {
    slow.Select(crowd, 0.05f, 1);
  }
  float maxDt = 0.0f;
  for (const auto &[id, dt] : slow.Select(crowd, 0.05f, crowd.size()))
  {
    maxDt = std::max(maxDt, dt);
  }
  Expect(maxDt <= UCreatureTickBudget::kMaxCreatureDt + 1e-6f,
         "time owed is capped");

  // Strides: near creatures think every tick, far ones every fourth, and the
  // far ones still get all of their time.
  {
    const std::vector<uint64_t> pair{1, 2};
    UCreatureTickBudget paced;
    std::map<uint64_t, int> count;
    std::map<uint64_t, float> sum;
    for (int tick = 0; tick < 40; ++tick)
    {
      for (const auto &[id, dt] :
           paced.Select(pair, 0.05f, pair.size(),
                        [](uint64_t id) { return id == 1 ? 1 : 4; }))
      {
        ++count[id];
        sum[id] += dt;
      }
    }
    Expect(count[1] == 40 && count[2] == 10, "stride sets the tick rate");
    Expect(std::abs(sum[1] - 2.f) < 1e-3f && std::abs(sum[2] - 2.f) < 1e-3f,
           "a rare tick carries the time of the skipped ones");
  }

  // Hitch frames with a time limit that lets one brain through: everybody
  // still gets a turn, in order, and loses no time.
  {
    std::vector<uint64_t> herd;
    for (uint64_t id = 10; id < 16; ++id)
    {
      herd.push_back(id);
    }
    UCreatureTickBudget limited;
    std::vector<uint64_t> order;
    std::map<uint64_t, float> sum;
    for (int tick = 0; tick < 12; ++tick)
    {
      const auto slice = limited.Select(herd, 0.05f, 4);
      Expect(!slice.empty(), "a hitch tick always offers somebody");
      order.push_back(slice[0].first);
      sum[slice[0].first] += slice[0].second;
      limited.ReturnUnticked(slice, 1);
    }
    for (size_t i = 0; i < order.size(); ++i)
    {
      Expect(order[i] == herd[i % herd.size()],
             "the ones left out go first next time");
    }
    Expect(std::abs(sum[15] - 0.6f) < 1e-3f, "time left out is kept");
  }

  std::cout << "creature_tick_budget_test: ok" << std::endl;
  return 0;
}
