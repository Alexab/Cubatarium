#include "World/Streaming/SeedDecisionPolicy.h"

#include <cstdlib>
#include <iostream>

namespace
{

int gFails = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL: " << msg << "\n";
    ++gFails;
  }
}

} // namespace

int main()
{
  using cutum::EvaluateSeedDecision;
  using cutum::SeedDecisionInput;

  // Include the old cheap-seed thresholds, queue-pressure override, and
  // idle frame boundary for both types of backend.
  for (bool preview : {false, true})
    for (bool moving : {false, true})
      for (bool underfoot : {false, true})
        for (bool can_seed : {false, true})
          for (int pending : {0, 16, 18, 20, 21, 30})
            for (double frame : {14.0, 18.0, 28.0, 28.1, 30.0, 36.0, 45.0})
            {
              const auto d = EvaluateSeedDecision(SeedDecisionInput{
                  underfoot, true, can_seed, moving, frame, pending, preview});
              if (moving || preview || !underfoot || !can_seed || frame > 28.0)
                Expect(!d.try_sync_seed && d.budget_ms == 0.0,
                       "a preview or unavailable full solve goes to the relight queue");
              else
                Expect(d.try_sync_seed && d.budget_ms == 3.5,
                       "idle CPU underfoot solve keeps its full relight budget");

              if (moving || underfoot || can_seed)
                Expect(d.priority_fifo, "urgent column keeps FIFO priority");
              else
                Expect(d.priority_fifo == (pending <= 20),
                       "idle unseedable column preserves the queue pressure threshold");
            }

  for (bool moving : {false, true})
  {
    const auto far = EvaluateSeedDecision({false, false, true, moving, 18.0, 0, false});
    Expect(!far.try_sync_seed && !far.priority_fifo, "far relight stays at normal priority");
  }

  if (gFails != 0)
  {
    std::cerr << gFails << " failures\n";
    return EXIT_FAILURE;
  }
  std::cout << "seed_decision_policy_test: OK\n";
  return EXIT_SUCCESS;
}
