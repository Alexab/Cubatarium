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
/// `perEvent` for every cell, at 60 frames a second plus that cost.
double Share(float target, double perStep, double perEvent, int *steps = nullptr)
{
  cutum::UFluidTickGovernor governor;
  double wall = 0.0, fluid = 0.0, frame = 1.0 / 60.0;
  int count = 0;
  for (int i = 0; i < 3000; ++i)
  {
    double cost = 0.0;
    if (governor.MayStep(target, frame))
    {
      const int events = governor.EventLimit(target, 128);
      cost = perStep + perEvent * events;
      governor.NoteStep(target, 128, events, cost);
      ++count;
    }
    frame = 1.0 / 60.0 + cost * 0.001;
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
  Share(0.f, 20.0, 0.5, &steps);
  Expect(steps == 3000, "without a target every frame may step");
  Expect(Share(0.f, 20.0, 0.5) > 0.8, "the unlimited case is really expensive");
  Expect(Share(6.f, 20.0, 0.5) < 0.22, "a costly flood keeps to a fifth of the time");
  Expect(Share(6.f, 0.5, 0.5) < 0.40, "cost per cell is reduced by smaller steps");
  Share(6.f, 0.5, 0.01, &steps);
  Expect(steps == 3000, "cheap fluids are never delayed");

  UFluidTickGovernor governor;
  governor.NoteStep(6.f, 128, 128, 60.0);
  Expect(governor.EventLimit(6.f, 128) == 12 && !governor.MayStep(6.f, 0.1),
         "an expensive step shrinks the next one and rests");
  Expect(governor.MayStep(6.f, 0.21), "the rest ends");
  governor.NoteStep(6.f, 128, 12, 600.0);
  Expect(governor.EventLimit(6.f, 128) == UFluidTickGovernor::kMinEvents &&
             governor.MayStep(6.f, UFluidTickGovernor::kMaxRestSec),
         "fluids never stop: a few cells at least twice a second");
  for (int i = 0; i < 40; ++i)
  {
    governor.NoteStep(6.f, 128, 8, 1.0);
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
