#include "World/Physics/FluidUpdateSet.h"
#include "World/Physics/FluidStepClock.h"

#include <cstdlib>
#include <iostream>

static void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << "liquid_queue_backpressure_test: " << message << std::endl;
    std::exit(1);
  }
}

int main()
{
  for (int fps : {20, 30, 60, 120, 144})
  {
    cutum::FluidStepClock clock;
    int steps = 0;
    for (int frame = 0; frame < 3 * fps; ++frame)
      if (clock.Advance(1.0 / fps))
      {
        ++steps;
        Expect(clock.tick == static_cast<uint64_t>(steps), "no skipped viscosity phase");
      }
    Expect(steps == 60, "fluid step count must not depend on rendering speed");
    Expect(clock.Advance(0.75) && !clock.Advance(0.001), "no catch-up burst after a stall");
    Expect(clock.Advance(0.0) && clock.tick == 62, "explicit stepping without wall time");
  }
  cutum::UFluidUpdateSet queue;
  cutum::PhysicsBudgets budgets;
  budgets.FluidBlocksPerTickMax = 2;
  budgets.LiquidQueueSoftLimit = 6;
  budgets.LiquidQueueHardLimit = 6;
  queue.SetBudgets(budgets);

  for (int i = 0; i < 6; ++i)
  {
    Expect(queue.Enqueue(glm::ivec3(i, 0, 0)), "fill to hard limit");
  }
  Expect(!queue.Enqueue(glm::ivec3(99, 0, 0)),
         "enqueue beyond hard limit should fail");
  Expect(queue.GetStats().Dropped > 0, "hard limit should drop overflow");
  Expect(queue.Size() <= static_cast<size_t>(budgets.LiquidQueueHardLimit),
         "queue depth must respect hard limit");

  const std::vector<glm::ivec3> batch = queue.PopBudgeted();
  Expect(!batch.empty(), "budgeted pop should drain some events");
  Expect(queue.GetStats().Processed >= batch.size(),
         "processed counter should advance");

  std::cout << "liquid_queue_backpressure_test: OK" << std::endl;
  return 0;
}
