#include "World/Physics/FluidTickGovernor.h"

#include <iostream>

namespace
{

int gFailures = 0;

void Expect(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "fluid_tick_governor_test: " << message << '\n';
    ++gFailures;
  }
}

/// Share of wall time taken by fluids whose step costs `perStep` plus
/// `perEvent` for every cell, in a game that needs `others` ms for the rest.
double Share(float minimum, double others, double perStep, double perEvent,
             int *steps = nullptr)
{
  cutum::UFluidTickGovernor governor;
  double wall = 0.0, fluid = 0.0, frame = others * 0.001;
  int count = 0;
  for (int i = 0; i < 3000; ++i)
  {
    double cost = 0.0;
    const float target = governor.TargetMs(minimum, frame);
    if (governor.MayStep(target, frame))
    {
      const int events = governor.EventLimit(target, 128);
      cost = perStep + perEvent * events;
      governor.NoteStep(target, 128, events, cost);
      ++count;
    }
    frame = (others + cost) * 0.001;
    wall += frame;
    fluid += cost * 0.001;
  }
  if (steps)
  {
    *steps = count;
  }
  return fluid / wall;
}

} // namespace

int main()
{
  using cutum::UFluidTickGovernor;
  int steps = 0;
  Share(0.f, 32.0, 20.0, 0.5, &steps);
  Expect(steps == 3000, "without a minimum every frame may step");
  Expect(Share(0.f, 32.0, 20.0, 0.5) > 0.7, "the unlimited case is really expensive");
  Expect(Share(6.f, 32.0, 20.0, 0.5) < 0.22, "a slow machine keeps a flood small");
  Expect(Share(6.f, 32.0, 0.5, 0.5) < 0.28, "also when the cost is per cell");
  Share(6.f, 16.0, 10.0, 0.04, &steps);
  Expect(steps == 3000, "a flood that fits 30 frames a second is not delayed");
  Expect(Share(6.f, 16.0, 20.0, 0.1) > 0.3, "a fast machine floods nearly as before");
  Share(6.f, 60.0, 0.5, 0.01, &steps);
  Expect(steps == 3000, "cheap fluids are never delayed");

  UFluidTickGovernor governor;
  Expect(governor.TargetMs(6.f, 0.020) == 13.f && governor.TargetMs(6.f, 0.060) == 6.f &&
             governor.TargetMs(0.f, 0.020) == 0.f,
         "fluids get the time left in a frame and at least the minimum");
  governor.NoteStep(6.f, 128, 128, 60.0);
  Expect(governor.TargetMs(6.f, 0.080) == 13.f, "their own time does not count against them");
  Expect(governor.EventLimit(6.f, 128) == 12 && !governor.MayStep(6.f, 0.3),
         "an expensive step shrinks the next one and rests");
  Expect(governor.MayStep(6.f, 0.04), "the rest ends");
  for (int i = 0; i < 5; ++i)
  {
    governor.NoteStep(6.f, 128, 32, 600.0);
  }
  Expect(governor.EventLimit(6.f, 128) == UFluidTickGovernor::kMinEvents &&
             governor.MayStep(6.f, UFluidTickGovernor::kMaxRestSec),
         "fluids never stop: some cells at least twice a second");
  for (int i = 0; i < 40; ++i)
  {
    governor.NoteStep(6.f, 128, 32, 1.0);
  }
  Expect(governor.EventLimit(6.f, 128) == 128, "cheap steps restore the full budget");
  Expect(governor.EventLimit(6.f, 4) == 4, "the configured budget stays the upper bound");
  governor.NoteStep(6.f, 128, 0, 100.0);
  Expect(governor.MayStep(6.f, 0.0), "a step without fluid cells costs nothing");
  if (gFailures == 0)
  {
    std::cout << "fluid_tick_governor_test: PASS\n";
  }
  return gFailures == 0 ? 0 : 1;
}
